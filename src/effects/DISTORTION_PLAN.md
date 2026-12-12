# Distortion + Oversampling — Plan & Handoff

**Date:** 2026-12-11
**Scope:** New effect chain for the Tonewheel organ: an oversampling/decimation DSP module, the saturation/distortion that uses it, and a simple IIR speaker simulation after it — all done.
**Status:** *Oversampler, distortion and speaker simulation implemented and verified.* Distortion decisions taken during implementation: memoryless asymmetric-`tanh` curve (negative saturation 0.85, no transient-response emulation), drive-linked pre-shaper smoothing lowpass (18 kHz open up to 0.25 drive, tightening to 2.5 kHz at full drive — fixes metallic highs on bright registrations at high gain), post-shaper one-pole tone lowpass (1.2–18 kHz), DC blocker after the shaper, all four oversampling ratios preallocated and switchable at runtime (§3.3 option 2), `--drive` enables distortion, bypass is bit-exact. The speaker stage (`speaker_simulator`, `--speaker`, off by default) is a fixed 5-biquad IIR response, post-distortion/pre-Leslie; it was briefly called "cabinet" and renamed — it is not a guitar-cab IR, and the Leslie is the cabinet in this chain. There is a known pre-existing audio-thread allocation in `processEffects()` (see §7) that this work did not make worse.

This document is self-contained: everything needed to continue the work without the original conversation is here, including the exact API, the verification method and its numbers, and per-task acceptance checks.

---

## 1. Goal

The README and `REFACTOR_STATUS.md` have long listed "saturation/distortion" and "overdrive" as planned. The plan is:

1. A reusable **oversampling → decimation** module with proper anti-imaging (smoothing) and anti-aliasing filters, ratios 2x/4x/8x. ✅ **Done.**
2. A **distortion** effect built on top of it, with drive / tone / output, parameter smoothing, DC blocking, and selectable oversampling ratio. ✅ **Done.**
3. A simple **IIR speaker simulation** (no long FIR impulse response), fixed voicing. ✅ **Done.**

Signal placement target: mono organ signal **after synthesis, before the Leslie** (authentic: the amp overdrive feeds the rotating speaker), bypassable.

```
generateSample() ─ mono ─► [ Distortion (oversampled) ] ─► [ Speaker (IIR, optional) ] ─► [ Leslie ] ─► [ Reverb ] ─► stereo
```

---

## 2. Delivered: `src/effects/oversampler.h`

Header-only template (`float`/`double`), namespace-free like the other effects. Real-time safe: **all allocation happens in the constructor**; `upsample()`/`downsample()` never allocate or throw on the normal path.

### 2.1 Design

- Ratio is restricted to **1x, 2x, 4x, 8x** and built by cascading identical **2x** stages (1/2/3 stages).
- Each stage is a **linear-phase polyphase FIR half-band**, Kaiser-windowed sinc, `taps_ = 63`, cutoff at `fs/4` (true half-band: every other tap is exactly zero), Kaiser `beta = 9.0` (~90 dB stopband). The prototype is split into even/odd polyphase branches.
- **Upsample:** zero-stuff → anti-imaging filter with **gain 2** (undoes the zero-stuff half-average).
- **Downsample:** anti-aliasing filter with **gain 1** → drop every other sample.
- Both directions share one coefficient set (only the passband gain differs), so an up→down round trip is unity gain.

Chain per 2x stage:

```
upsample:   x → [zero-stuff] → anti-imaging half-band (gain 2) → hi-rate
downsample: hi-rate → anti-aliasing half-band (gain 1) → [drop] → x
```

Terminology note: the **anti-imaging** (interpolation) filter is the "smoothing" filter — it removes the images created by zero-stuffing; the **anti-aliasing** (decimation) filter removes content above the base Nyquist before decimation. If a *separate* parameter smoother / post-distortion tone smoother was intended by "smoothing filters", that belongs in the distortion module (§3), not here.

### 2.2 API

```cpp
#include "effects/oversampler.h"

oversampler<float> os(/*factor*/ 4, /*channels*/ 2, /*max_frames*/ 128);

// Planar per channel: input[ch*frames + i]
os.upsample(input, frames);            // fills internal buffer, frames*factor per channel
float* hi = os.oversampled();          // stride = os.oversampled_stride()
size_t stride = os.oversampled_stride();
for (int ch = 0; ch < 2; ++ch)
    for (size_t i = 0; i < frames * 4; ++i)
        hi[ch * stride + i] = distort(hi[ch * stride + i]);

os.downsample(output, frames);         // output may alias the upsample() input (in place)
```

| Method | Notes |
|---|---|
| `oversampler(factor, channels, max_frames)` | `factor ∈ {1,2,4,8}`; throws `std::invalid_argument` otherwise. |
| `upsample(const T*, size_t frames)` | Throws if `frames > max_frames`. |
| `downsample(T*, size_t frames)` | In-place safe w.r.t. the `upsample` input. |
| `oversampled()` / `oversampled_stride()` | Internal hi-rate buffer for in-place nonlinearity. |
| `reset()` | Clears all filter state, keeps allocation. |
| `factor()`, `channels()`, `max_frames()` | Accessors. |
| `latency()` | Round-trip group delay in base-rate samples (for dry/wet delay comp): 31 / 46.5 / 54.25 for 2x / 4x / 8x. |

### 2.3 Verification (already passing)

Harness (ephemeral, recreate if missing): `/tmp/opencode/oversampler_test.cpp`, `/tmp/opencode/analyze_os.py`, plus `/tmp/opencode/os_extra.cpp`.

```bash
cd /home/emanuele/Documents/projects/audio/Tonewheel
g++ -std=c++17 -O2 -Wall -Wextra -Isrc /tmp/opencode/oversampler_test.cpp -o /tmp/opencode/os_test
/tmp/opencode/os_test >/dev/null && python3 /tmp/opencode/analyze_os.py
```

Results:

| Check | Result |
|---|---|
| Polyphase vs naive zero-stuff+FIR reference | max diff **3.3e-16** (up), **4.4e-16** (down) |
| Round-trip DC gain, 1x/2x/4x/8x | **1.000000** for all |
| 1 kHz round-trip amplitude, 1x/2x/4x/8x | 1.000000 / 0.999994 / 0.997851 / 0.999457 |
| Stereo + in-place == out-of-place | **bit-identical** |

Anti-aliasing of a hard-clipped sine (f0 = 3.35 kHz, drive ×10, amp 0.7; spurious = energy not near a true odd harmonic):

| ratio | spur energy | spur % | vs 1x |
|------:|------------:|-------:|------:|
| 1x | 2.133e+06 | 1.128 % | 1.0 |
| 2x | 4.234e+04 | 0.023 % | 0.020 |
| 4x | 4.186e+03 | 0.002 % | 0.0020 |
| 8x | 1.558e+02 | 0.0001 % | 0.0001 |

≈ −17 / −27 / −41 dB of alias reduction for 2x / 4x / 8x.

---

## 3. Distortion module (implemented as `src/effects/distortion.h/.cpp`)

Proposed files: `src/effects/distortion.h` + `src/effects/distortion.cpp` (non-template, matching the `reverb`/`leslie` layout; add the `.cpp` to `CMakeLists.txt` `SOURCES`). Work in `float` to match the synth; the oversampler is instantiated as `oversampler<float>`.

### 3.1 Proposed API

```cpp
class distortion {
public:
    distortion(double sample_rate, size_t max_block, int oversampling /* 1,2,4,8 */);

    void setEnabled(bool on);
    void setDrive(float drive);      // 0..1, mapped internally to pre-gain
    void setTone(float tone);        // 0..1, post-nonlinearity tilt/LPF
    void setOutput(float output);    // 0..1, makeup/output level
    void reset();

    bool isEnabled() const;
    int oversampling() const;

    // Mono, in place.
    void process(float* buffer, size_t frames);

private:
    // ... oversampler<float> oversampler_; smoothers; tone one-pole; DC blocker; params
};
```

Parameter setters are called from the MIDI/UI side; store as `std::atomic<float>` and smooth internally over ~10–30 ms (one-pole: `cur += (target - cur) * coeff`, coeff from the smoothing time), matching the synth's existing smoothing convention. Do not allocate in `process()`.

### 3.2 DSP block (per oversampled sample)

1. **Pre-gain** = `driveGain(drive)`, e.g. `1 + drive * 24` (+0…+28 dB), smoothed.
2. **Nonlinearity** — asymmetric `tanh` (positive saturation 1.0, negative 0.85; C1 at zero, even harmonics for tube character, no transient-response emulation). As implemented, a drive-linked pre-smoothing lowpass precedes the pre-gain (see Status): bright partials are rolled off before they can hammer the curve at high gain.
3. **DC blocker** after the nonlinearity (asymmetry introduces DC): `y = x - x1 + R*y1`, `R ≈ 0.9995` at 44.1 kHz (scale with sample rate). One state per channel if stereo later.
4. **Tone** — one-pole lowpass (reuse the `one_pole_filter` pattern from `leslie.h`, correctly implemented) with cutoff swept ~1.5 kHz (dark) … 18 kHz (open); keep state across blocks.
5. **Output level** = `outputGain * (1 / (1 + drive * k))` makeup, smoothed.
6. **Bypass:** when `!enabled`, copy input to output unchanged (no oversampling cost).

Note: because drive is a pre-gain into a saturator, the perceived level drops as drive rises; the makeup term in step 5 is what keeps the perceived loudness roughly constant across the drive sweep.

### 3.3 Oversampling ratio at runtime

The `oversampler` allocates per ratio. Two options:

- **Simple (recommended):** fix the ratio at construction; changing it means re-creating the `distortion` off the audio thread (e.g. rebuild on a preset change).
- **Runtime switch without allocation:** construct three `oversampler<float>` instances up front (2x/4x/8x) plus a 1x passthrough, and select one in `process()`. Only the selected instance's state advances; `reset()` the others when switching to avoid a stale tail.

---

## 4. Integration

### 4.1 `src/synth/tonewheel_synth.h` / `.cpp`

- Add `#include "../effects/distortion.h"` (or a forward declaration + pointer, like `leslie_`/`reverb_`).
- Add a `DistortionParams` struct of `std::atomic` values (enabled, drive, tone, output, oversampling) next to `LeslieParams`/`ReverbParams`.
- In `allocateEffects()`: create the `distortion` instance (preallocated with `maxBlockSize_`).
- Add setters: `setDistortionEnabled`, `setDistortionDrive`, `setDistortionTone`, `setDistortionOutput`, `setOversampling`.
- Apply it in `process()` between the `generateSample()` loop and `processEffects()`:

```cpp
for (size_t i = 0; i < frames; ++i) tempBuffer_[i] = generateSample();
if (distortion_) distortion_->process(tempBuffer_.data(), frames);   // mono, pre-Leslie
processEffects(output, frames);
```

- Destructor: `delete distortion_;`. `reset()`: `distortion_->reset();`.

### 4.2 `src/main_standalone.cpp`

Mirror the existing reverb/Leslie options:

| Option | Meaning |
|---|---|
| `--drive <0-100>` | distortion drive (%) |
| `--dist_tone <0-100>` | tone (%) |
| `--dist_output <0-100>` | output level (%) |
| `--oversample <1\|2\|4\|8>` | oversampling ratio (default 4) |
| `--no_distortion` | bypass (default: off/bypassed) |

Add fields to `Config`, `getopt_long` entries, `configureSynth()` calls, and `printUsage()`.

### 4.3 `CMakeLists.txt`

Add `src/effects/distortion.cpp` to `SOURCES`. `oversampler.h` is header-only, so it needs no entry.

---

## 5. Verification plan

Reuse and extend the oversampler harness.

1. **Alias test (primary):** swept-sine or clipped-sine through the distortion at 1x vs 2x/4x/8x; measure spurious (non-harmonic) energy with `/tmp/opencode/analyze_os.py`. Expect the §2.3 trend (≈ −17/−27/−41 dB).
2. **Unity bypass:** with `enabled = false`, output must equal input bit-for-bit.
3. **DC:** zero-mean input with asymmetric waveshaper → output DC ≈ 0 (measure mean of a long block).
4. **Zipper noise:** ramp `drive` and `output` across a block; no steps/clicks; smoothing converges in ~10–30 ms.
5. **Gain staging:** perceived level roughly constant across the drive sweep (RMS within a few dB, thanks to makeup).
6. **CPU:** confirm 8x is acceptable for the standalone (single core, 44.1/48 kHz, stereo).

---

## 6. Acceptance checks (per task)

- **Oversampler:** reference match < 1e-12; DC gain = 1 within 1e-5; alias reduction monotone with ratio. ✅ Met.
- **Distortion core:** bypass is bit-exact; DC < −60 dBFS on asymmetric shaping; no NaN/Inf at full drive.
- **Smoothing:** drive/output sweeps produce no discontinuity > one sample of expected slope.
- **Integration:** `--no_distortion` sounds identical to the pre-distortion build; enabling drive audibly adds harmonics without gritty aliasing at 2x+.
- **Build:** clean `-Wall -Wextra` build; `cmake --build` succeeds; no new audio-thread allocations (see §7).

---

## 7. Known pre-existing issue (do not regress)

`TonewheelSynth::processEffects()` (`src/synth/tonewheel_synth.cpp` ~L597) uses `static thread_local std::vector<double>` and calls `.resize()` **every block**, i.e. it may allocate in the audio callback. It is outside this task, but:

- The distortion must not add allocations to `process()`.
- If revisit is in scope, preallocate those scratch buffers in `allocateEffects()` (they only depend on `maxBlockSize_`) and `std::fill` the used span. This mirrors the fix already applied to `reverb.cpp` ("Fix scratch: reverb block-size mismatch + RT-safe buffers", commit `4a1468c`).

---

## 8. Open questions / decisions

1. **Filter topology:** FIR half-band (linear phase, ~90 dB, more latency/CPU) is implemented. Switch to polyphase IIR (elliptic/all-pass) only if CPU/latency becomes a problem — expect phase smear, which matters around a nonlinearity.
2. **Placement:** pre-Leslie (mono, authentic) is assumed. A post-Leslie stereo distortion variant would need `channels = 2` and a stereo-aware tone/DC stage.
3. **Waveshaper:** `tanh` first, with an enum seam for tube/diode variants. Confirm the desired character (warm tube vs hard fuzz).
4. **"Smoothing filters":** interpreted as the anti-imaging interpolation filters. If a separate parameter smoother or post-distortion tone smoother was meant, add it to the distortion module.
5. **Runtime ratio switching:** fixed-at-construction (simple) vs preallocated 2x/4x/8x instances + selection (§3.3).

---

## 9. Task checklist

- [x] Oversampler module `src/effects/oversampler.h` (2x/4x/8x, anti-imaging + anti-aliasing half-band, polyphase, RT-safe).
- [x] Verify vs reference, DC/passband gain, aliasing reduction, stereo/in-place.
- [x] `src/effects/distortion.h` / `.cpp`: waveshaper + drive/tone/output + DC block, smoothed.
- [x] Selectable oversampling ratio (preallocated 1x/2x/4x/8x instances, runtime switch).
- [x] Synth params, setters, `allocateEffects()`, `process()` insertion, destructor/reset.
- [x] CLI options + `configureSynth()` + `printUsage()`.
- [x] `CMakeLists.txt` source entry; clean `-Wall` build (pre-existing `-Wreorder`/unused warnings in `tonewheel_synth.cpp` untouched).
- [x] Verification: alias, bypass bit-exact, DC, zipper, gain staging, CPU (≈11 % core at 4x, ≈24 % at 8x, mono 48 kHz).
- [ ] (Optional) make `processEffects()` scratch buffers RT-safe (§7).

---

## 10. File map

| Path | Role |
|---|---|
| `src/effects/oversampler.h` | **Done.** Polyphase FIR half-band 1x/2x/4x/8x up/down. |
| `src/effects/distortion.h/.cpp` | **Done.** Asymmetric-`tanh` saturation using the oversampler, tone LP, DC block, runtime ratio switch. |
| `src/effects/speaker.h/.cpp` | **Done.** Fixed IIR (5-biquad) speaker response, post-distortion/pre-Leslie, `--speaker` opt-in. (Renamed from "cabinet": not a guitar-cab IR, and the Leslie is the cabinet in this chain.) |
| `src/synth/tonewheel_synth.h/.cpp` | Effect ownership, params, insertion point (`process()` L642, `processEffects()` L597). |
| `src/leslie/leslie.h` | `one_pole_filter` / `biquad_filter` patterns to reuse for tone. |
| `src/reverb/reverb.h/.cpp` | Layout/style reference for a header+cpp effect. |
| `src/main_standalone.cpp` | CLI wiring. |
| `CMakeLists.txt` | `SOURCES` list. |
| `/tmp/opencode/oversampler_test.cpp`, `analyze_os.py`, `os_extra.cpp` | Verification harness (ephemeral). |

---

*Built on the same conventions as `REFACTOR_PLAN.md` and `src/leslie/review.md`: findings/tasks carry an implementation hint and an acceptance check so the work can be continued and verified independently.*
