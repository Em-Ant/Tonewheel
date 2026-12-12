# Refactor Status — Tonewheel Organ

_Last updated: 2026-12-12 (percussion port, attack retime, retrigger fix). This file
replaces the earlier `REFACTOR_COMPLETE.md`, which claimed completion
prematurely: several items below were found broken only when the refactor
was actually built and run for the first time._

## TL;DR

- The refactored engine + standalone **build and run** (`tonewheel` target).
- The original monolith is kept buildable as `tonewheel_old` for A/B comparison.
- **Not finished:** final listening validation is still pending (see "Left
  to do"). Percussion has since been ported (simplified monolith behavior,
  RC-retimed); a per-note ADSR still does not exist (held-note gate +
  per-wheel smoothing remain).

## New architecture

```
┌──────────────────────────────────────────────────────────────────┐
│ src/main_standalone.cpp  (thin wrapper, owns I/O)                │
│                                                                  │
│  CLI (getopt_long) ──► Config ──► configureSynth() ──┐           │
│                                                      ▼           │
│  RtAudio callback (audio thread):                    │           │
│    1. poll RtMidiIn ──► processMidi() ───────────────┤           │
│    2. synth.process(float* planar stereo, frames) ◄──┘           │
│  main thread: cin.get() / signal handler ──► stop, delete, exit  │
└──────────────────────────────┬───────────────────────────────────┘
                               ▼
┌──────────────────────────────────────────────────────────────────┐
│ src/synth/tonewheel_synth.{h,cpp}  (tonewheel::TonewheelSynth)   │
│                                                                  │
│  Parameters: std::atomic targets + per-block smoothed values     │
│    drawbars[9], volume, chorus, tremulant level/freq,            │
│    crosstalk, transientMs, Leslie (enabled/speed/width),         │
│    reverb (room/damping/dry/wet)                                 │
│                                                                  │
│  MIDI: note on/off (MIDI 36–96 → internal 0–60, all 61 keys)     │
│        CC70 drawbar (encoded bar*10+digit), CC64 Leslie toggle   │
│                                                                  │
│  process():                                                      │
│    updateParameterSmoothing()   (incl. gain-staging recompute)   │
│    tickPercussion() + updatePercussionTargets()  (RC envelope)   │
│    setTargetLevels()            (wire matrix + scaled crosstalk) │
│    setLevelSteps()              (exponential transient tracking) │
│    generateSample() × frames    (91 wheels, 36 chorus osc.,      │
│                                  tremulant, compressor)          │
│    processEffects()             (float→double conversions)       │
└──────────────┬───────────────────────────────────┬───────────────┘
               ▼                                   ▼
┌────────────────────────────┐   ┌─────────────────────────────────┐
│ src/leslie/leslie.cpp      │   │ src/reverb/reverb.cpp           │
│ leslie_simulator           │   │ reverb: 8 comb + 4 allpass / ch │
│ horn/drum Doppler model,   │   │ planar stereo, 15% cross-mix,   │
│ stereo width, speed ramps. │   │ runtime set_parameters()        │
│ Bypassed ⇒ mono→L/R copy.  │   │ (room = comb gain)              │
└────────────────────────────┘   └─────────────────────────────────┘
      Signal flow:  tonewheels (mono, float)
                    → Leslie (stereo, double)
                    → Reverb (planar stereo, double)
                    → RtAudio FLOAT32 NONINTERLEAVED planar buffer
```

Threading / formats:

- **Single audio thread** does MIDI polling + synthesis + effects (no mutex;
  the monolith used a mutex between the RtMidi callback thread and audio).
  Parameter setters are atomic; MIDI-originated changes (CC70/CC64) are
  applied on the audio thread via `processMidi()`.
- `TonewheelSynth::process(float* output, size_t frames)` writes **planar**
  stereo: `output[0..frames)` = L, `output[frames..2*frames)` = R.
- Sample rate and block size are fixed at construction (from CLI). If
  RtAudio hands back a larger block than requested, `process()` grows its
  scratch buffers instead of overflowing.
- Old-only files `src/adsr.cpp`, `src/perc_envelope.cpp`, `src/tonewheel.cpp`
  are used **only** by the `tonewheel_old` target. `old_stuff/` contains
  older archived variants.

## Build

```bash
cmake -S . -B build && cmake --build build -j4
./build/tonewheel      # refactored standalone (default target)
./build/tonewheel_old  # original monolith, for A/B
make -C build run      # = tonewheel -M2 -A2 -d 888000000 (jazz registration)
```

CLI is largely compatible with the monolith (`-s -b -d -V -c -t -f -x
-T -r -D -W -M -A -h`, `--no_leslie`, `--leslie_width`), plus the old
`-l/--leslie_speed`, `-L/--leslie_disable` aliases restored, and the
monolith's `-P/-F/-S` percussion flags restored. Exit code:
`--help` → 0, bad options → 1.

## Done

- [x] **Engine extraction** — `TonewheelSynth` owns all state (sine table
      incl. the original 0.048 2nd-harmonic term, gear ratios, wire matrix,
      chorus oscillators, tremulant, compressor); no globals; instances are
      independent (plugin-ready shape). Percussion ported (see below);
      still no per-note ADSR (held-note gate + per-wheel smoothing).
- [x] **Effects integration** — Leslie + reverb inside the synth, signal
      flow as above; Leslie bypass copies mono to L/R; reverb parameters
      are runtime-settable via `reverb::set_parameters()`.
- [x] **Standalone wrapper** — RtAudio setup, RtMidi **polling** in the
      audio callback (reused `thread_local` scratch; no per-block
      allocation when idle), CLI parsing, device listing/selection,
      Ctrl+C/Enter cleanup.
- [x] **CMake wiring** — `tonewheel` builds the refactor;
      `tonewheel_old` builds the monolith. (Previously CMake still built
      only the monolith, so the refactor was never compiled.)
- [x] **Percussion port** — simplified monolith behavior inside the synth
      (no legacy `perc_envelope` link): single-trigger global envelope
      (`-P` harmonic, `-F` fast, `-S` soft), additive ping on the selected
      harmonic wheel of every held note, 1' drawbar muted while on.
      Attack 2 ms; segment times retimed from the AO-28 RC circuit
      (C31 0.33 µF; R58 4.7 MΩ slow τ≈1.55 s, R57‖R58 fast τ≈0.38 s;
      audible decay ends ≈3.7 s slow / ≈0.9 s fast, crossing 0.26 at
      ≈1.73 s / ≈0.42 s) — the monolith's 120/500+120/600 ms constants
      were ~3.5× too fast. C31 recharge (τ≈34 ms) scales retrigger
      amplitude after short all-keys-up gaps. Not ported (simplified
      behavior, by choice): fast-decay +50 % loudness compensation and
      normal-mode sustained attenuation.
- [x] **Key click** — `src/synth/key_click.{h,cpp}`: per-key-press bursts of
      band-passed (900–1500 Hz HP / 4.5–7 kHz LP one-poles) white noise with
      an exponential envelope (τ ≈ 0.55–1.15 ms), generated on the fly by a
      16-voice round-robin pool (no noise buffer/sample to loop-seam or
      resample). Gain, τ, cutoffs and a ≤0.4 ms onset smear are randomized
      per trigger; note-off fires a softer (×0.35), shorter tick. Inserted
      in `generateSample()` under the shared volume/compressor gain but not
      the tremulant. `setKeyClickLevel(0..1)`, CLI `-K/--key_click 0-100`
      (default 20; 35 measured in the harness below was judged too loud by
      ear). Independent of drawbars and MIDI velocity, like the
      contacts themselves. A per-note 25 ms debounce stops a virtual
      keyboard's rapid off/on pairs from restacking clicks; the note gate
      itself is unaffected. Duplicate note-ons (auto-repeat without an
      intervening note-off) were already rejected by the held-note guard.
- [x] **Polyphony cap removed** — held notes are a fixed `bool[61]` gate
      (all wheels run continuously, so notes are only gates; the old
      16-note list silently dropped the 17th note).

### Bugs found by actually running it, and fixed

These were found by compiling the refactor manually, driving it offline
with synthetic MIDI, and comparing spectra against the monolith:

1. **NaN after ~0.33 s** — `getTremulantValue()` read `tremulantWave_[48]`
   on a 48-entry array (OOB read of padding garbage; recirculated forever
   in the reverb). Array is now `TREM_SIZE+1` with a 0.0 endpoint.
2. **Heap overflow** when RtAudio returns `frames > maxBlockSize`
   (ASan-confirmed in `process()`). Buffers now grow on demand.
3. **Dead parameters** — `normalizedVolume_` was frozen at constructor
   defaults (`-V` inaudible), and reverb setters stored atomics that
   nothing read (`-T/-r/-D/-W` inaudible). Gain staging is now recomputed
   from smoothed parameters per block; reverb gained
   `comb_filter::set_gain/set_damping` + `reverb::set_parameters()`.
4. **Lost MIDI controls** — CC70 (drawbars) and CC64 (Leslie slow/fast)
   from the monolith's `midicbk()` were dropped; restored in
   `processMidi()`.
5. **Frozen drawbars on held notes** — level steps were only computed
   during the attack transient window, so drawbar changes while holding
   a note never reached the output. Steps are now recomputed from the
   current target every block (exponential approach, 1/transient per block).
6. **Crosstalk too strong** — the monolith's `crosstalk()` was never
   called (xtalk only fed gain normalization), but the refactor applied
   it at full strength into the audio: e.g. a ~6%-amplitude 4704 Hz
   partial cluster for middle C (audible FM-like ringing + aliasing
   through the 1024-point table). Kept as a feature but scaled ×0.1
   (~0.5% at the default `-x5`); −20 dB on that partial, verified by FFT.
7. **Missing denormal flush** — the monolith set FTZ/DAZ every callback;
   the refactor didn't. Restored in `process()` (reverb/Leslie tails
   decaying into subnormals can spike block times into xruns).
8. **Standalone leftovers** — removed an auto-play test note that droned
   forever (no note-off) and printed via `std::cout` on the audio thread;
   drawbar digit `9` clamped to 8; `--tremulant_freq` alias added;
   reverb defaults restored to the monolith's 0.84/0.2/0.1/0.8;
   Leslie speeds set to the original 45/400 RPM presets.
9. **Flat Leslie stereo image** (inherited config, present in the old
   sound too — not a refactor regression): mics were 0.8 m away and only
   42° apart (spread formula capped at 60°), with strong common-mode
   rear reflections; measured L/R envelope phase difference was ~35°,
   i.e. a tremolo/chorus pulse in place. Retuned in `leslie.cpp`:
   spread formula now up to 180° (default width 0.7 ⇒ 126°), mic
   distance 0.8 m → 0.5 m, reflection gains halved, horn directivity
   0.85+0.15·cos → 0.70+0.30·cos. Measured after: phase difference
   ~126°, L/R correlation 0.82 → 0.36, envelopes anti-correlated at
   lag 0. `--leslie_width` still scales the spread.

10. **Percussion trigger delay + retrigger loop** — the ping was triggered
    from the block tick (Idle→Attack burned a whole block before the
    attack started: up to ~23 ms flam at 1024-frame buffers) and re-armed
    after a single empty block. With a PC-keyboard virtual keyboard whose
    auto-repeat sends NoteOff in one poll and NoteOn in the next, holding
    a low B looped full-volume plucks forever (RMS stuck ≈0.09). Fixed:
    trigger on the note-on event, recharge-scaled amplitude (τ≈34 ms —
    a 2.9 ms gap now refires at ~8 %), percussion ramp capped at ~3 ms.
    Legit detached taps (≥80 ms gaps) still retrigger at ~90 %.
11. **Churchy attack** — `transientMs` 8 ms was block-quantized into an
    exponential τ≈8.7 ms (≈26 ms to 95 %; worse at large buffers). Real
    Hammond contacts settle in a few ms (rectangular envelope + ~2.5 ms
    key-click). Now a fractional τ = 2 ms default (attack and release);
    measured fundamental reaches steady level within ~2–4 ms.
12. **Percussion attack** 8 ms → 2 ms (hardware onset is immediate;
    2 ms is dezippering only).

## Left to do

- [ ] **Listening validation / A-B** — offline spectra now match the
      monolith closely for steady notes (RMS within ~0.2% on test notes),
      and live runs show 0 xruns, but the user reported "scratches"
      (addressed by items 6–7 above) — **retest pending**. If crackle
      persists, capture the exact flags (`-s/-b/-A/-M`): the new engine
      costs ~840 µs vs ~565 µs per 128-frame block @44100, so high sample
      rates / tiny buffers eat the deadline margin first.
- [ ] **Sample-accurate MIDI** — MIDI is still polled once per block, so a
      tap that starts and ends within one poll is inaudible (true for
      normal notes too, not just percussion). Needs event splitting if
      very fast staccato at large buffers matters.
- [ ] **Per-note ADSR parity (optional)** — synth still uses held-gate +
      per-wheel level-step smoothing instead of the monolith's per-note
      `adsr`; decide whether attack/release differences justify porting it.
- [ ] **Plugin wrappers** (VST3/AU/LV2/CLAP) — not started; the engine API
      (`process(float*, frames)` planar, atomic setters, `processMidi`)
      is shaped for it. Also future: GUI, presets. (Distortion and
      speaker simulation have landed in `src/effects/`; see
      `src/effects/DISTORTION_PLAN.md`.)
- [ ] **Cleanup / hardening**
  - Signal handler still does iostream/`delete`/`exit()` from signal
    context (works in practice; not async-signal-safe).
  - Pre-existing warnings in `tonewheel_synth.cpp`: `-Wreorder` in the
    ctor initializer list, unused variable in `setSampleRate()`.
  - Synth header reverb defaults (0.5/0.5/0.5/0.3) differ from the
    standalone's config defaults (0.84/0.2/0.1/0.8, matching the
    monolith); the standalone overrides them before the stream starts.
  - Leslie slow drum speed is 45×0.85 ≈ 38 RPM vs the monolith's 40.
  - CPU optimization if high sample rates are needed (per-sample
    `floor()` in table lookups, per-block `log10/pow` in the compressor).
- [ ] **Remove the monolith** — after listening validation passes,
      delete `src/tonewheel.cpp`, `src/adsr.*`, `src/perc_envelope.*`
      and the `tonewheel_old` target (decide what to keep from
      `old_stuff/`).

## Verification performed (2026-12-11)

No test suite exists in the repo; verification was ad-hoc harnesses kept
outside the tree (`/tmp/opencode/tw-refactor-check/`):

- Both CMake targets build clean (only the pre-existing warnings above).
- Offline renders (`TonewheelSynth` vs monolith `wave()` on identical
  MIDI): steady-state RMS matches within ~0.2%; no NaN/clicks over
  2000-block chord sequences incl. note on/off and a CC70 drawbar change;
  ASan/UBSan clean incl. oversize-block case.
- FFT comparison per note (36/60/84/96): remaining old-vs-new differences
  are the intentionally scaled crosstalk partials (≈ −35…−45 dB rel.).
- Live runs on this machine (PulseAudio route and direct `-A2` hardware
  route): MIDI received completely, **0 RtAudio underflows**, capture
  analysis shows 0 clicks/gaps. Listening check by the user still pending.

### Percussion / attack round (2026-12-12)

Offline harnesses in `/tmp/opencode/` (`perc_test.cpp`, `perc_trigger.cpp`,
`perc_debug.cpp`, `attack_test.cpp`):

- Percussion: slow tail audible at 1 s, ratio at 3 s ≈0.095, silent after
  ~3.7 s; fast silent by 1.1 s; no legato retrigger; retrigger after
  all-release scaled by recharge (0.75 after a 50 ms gap); 1' muted only
  when percussion on; soft/normal gain ratio 0.6668; 61-note chord finite.
- Trigger patterns vs PC virtual keyboard: NoteOn-only and same-poll
  off/on auto-repeat decay singly; split-poll off/on previously looped
  (RMS stuck ≈0.09) and now decays (repeats at ~8 % amplitude).
- Normal attack: fundamental-only note reaches steady level within
  ~2–4 ms at the new τ=2 ms default.
- `make -n run` shows `tonewheel -M2 -A2 -d 888000000`.
- User listening check on the new percussion/attack/retrigger behavior
  still pending.

### Key-click round (2026-12-12)

Offline harness in `/tmp/opencode/keyclick_test.cpp` (unit + integration):

- Unit (`KeyClick` @44100, level 1): avg burst peak 2.40 pre-scale units,
  RMS decays to inaudible by ~8 ms and exactly 0 by 15 ms; successive
  bursts all differ; release bursts average ~31 % of note-on RMS; finite
  at 8 kHz (cutoffs clamped below Nyquist).
- Integration (jazz registration, dry chain): at the then-default level
  (0.35) the click peaks at 0.051 vs the note's 0.183 steady peak (0.28);
  release click peaks at 0.35× the note-on click. Through the default
  Leslie + very wet reverb chain the ratio is 0.14 (the chain attenuates
  and smears transients generally; the click is not lost).
- 10-note chord at level 1: finite, overall peak unchanged (1.34, set by
  the organ chord itself, click off = 1.35). Duplicate note-on render is
  bit-identical to the single-trigger render. ASan/UBSan clean.
- User listening check on click timbre/level still pending; tune with
  `-K` (constants in `key_click.cpp`: band, τ jitter, `MAX_GAIN`).
- Follow-up: user heard the 0.35 default as too loud and clicks repeating
  (suspected virtual-keyboard auto-repeat / reverb). Default lowered to
  0.20 (harness ratio now 0.159) and a per-note 25 ms retrigger debounce
  added: a same-key off/on pair inside 25 ms fires neither the release
  nor the repress click (verified: rapid off/on diff peak exactly 0;
  held+gap of ~87 ms each fires both). `-K 0` remains the off switch.
  If repeats persist at `-K 0`, they are not the click voice — test with
  reverb wet at 0 (`-W 0 -D 1`) to isolate the reverb next.

## Git state

Everything above except the key-click round is committed (`CMakeLists.txt`,
`src/main_standalone.cpp`, `src/synth/tonewheel_synth.{h,cpp}`, this file);
the key-click files (`src/synth/key_click.{h,cpp}` plus its wiring) are
uncommitted on top. Offline verification harnesses live outside the tree
in `/tmp/opencode/` and are not committed.
