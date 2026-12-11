# Refactor Status — Tonewheel Organ

_Last updated: 2026-12-11 (during standalone bring-up fixes). This file
replaces the earlier `REFACTOR_COMPLETE.md`, which claimed completion
prematurely: several items below were found broken only when the refactor
was actually built and run for the first time._

## TL;DR

- The refactored engine + standalone **build and run** (`tonewheel` target).
- The original monolith is kept buildable as `tonewheel_old` for A/B comparison.
- **Not finished:** percussion/ADSR were never ported, and final listening
  validation is still pending (see "Left to do").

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
│  MIDI: note on/off (MIDI 36–96 → internal 0–60, max 16 active)   │
│        CC70 drawbar (encoded bar*10+digit), CC64 Leslie toggle   │
│                                                                  │
│  process():                                                      │
│    updateParameterSmoothing()   (incl. gain-staging recompute)   │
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
make -C build run      # = tonewheel -M2 -A2 ; `run_old` for the monolith
```

CLI is largely compatible with the monolith (`-s -b -d -V -c -t -f -x
-T -r -D -W -M -A -h`, `--no_leslie`, `--leslie_width`), plus the old
`-l/--leslie_speed`, `-L/--leslie_disable` aliases restored. Exit code:
`--help` → 0, bad options → 1. **Not supported:** `-P/-F/-S` percussion
flags (see below) — they now print usage and exit 1.

## Done

- [x] **Engine extraction** — `TonewheelSynth` owns all state (sine table
      incl. the original 0.048 2nd-harmonic term, gear ratios, wire matrix,
      chorus oscillators, tremulant, compressor); no globals; instances are
      independent (plugin-ready shape). No ADSR/percussion (see gaps).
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

## Left to do

- [ ] **Percussion / ADSR port** — the biggest gap. The monolith shapes
      notes with `adsr` + `perc_envelope` (`-P` percussion drawbar,
      `-F` fast decay, `-S` soft); the synth has neither and uses an
      exponential level-step approximation instead. Sounds differ on
      attacks/releases and percussion is entirely missing.
- [ ] **Listening validation / A-B** — offline spectra now match the
      monolith closely for steady notes (RMS within ~0.2% on test notes),
      and live runs show 0 xruns, but the user reported "scratches"
      (addressed by items 6–7 above) — **retest pending**. If crackle
      persists, capture the exact flags (`-s/-b/-A/-M`): the new engine
      costs ~840 µs vs ~565 µs per 128-frame block @44100, so high sample
      rates / tiny buffers eat the deadline margin first.
- [ ] **Polyphony cap** — synth tracks max 16 active notes (extra notes
      are silently dropped; no voice stealing). The monolith allowed all
      61 keys via envelopes.
- [ ] **Plugin wrappers** (VST3/AU/LV2/CLAP) — not started; the engine API
      (`process(float*, frames)` planar, atomic setters, `processMidi`)
      is shaped for it. Also future: GUI, presets, distortion
      (see untracked `DISTORTION_PLAN.md` / `src/effects/`).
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

## Git state

Modified: `CMakeLists.txt`, `src/synth/tonewheel_synth.{h,cpp}`,
`src/reverb/reverb.{h,cpp}`. Untracked (created during the refactor,
not yet committed): `src/main_standalone.cpp`, this file,
`DISTORTION_PLAN.md`, `src/effects/`, `src/leslie/review.md`.
