#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <memory>

#include "oversampler.h"

/**
 * Tube-style saturation for the mono organ signal, placed after synthesis
 * and before the Leslie (a driven amp feeding the rotating speaker).
 *
 * Chain (mono, in place):
 *
 *   x -> pre-smoothing LP -> [oversample] -> drive pre-gain -> asymmetric
 *     soft clip -> [decimate] -> DC block -> tone lowpass -> makeup/output -> y
 *
 * The waveshaper is a memoryless curve that mimics a triode stage's
 * transfer shape without emulating its transient response (bias shift,
 * coupling-cap sag, slew limiting are deliberately not modelled):
 *
 *   u >= 0:  y = tanh(u)
 *   u <  0:  y = 0.85 * tanh(u / 0.85)
 *
 * Positive peaks saturate at +1 and negative peaks at -0.85, so the curve
 * is C1-smooth at zero yet asymmetric: a sine gains even harmonics (the
 * tube character) on top of the dominant odd harmonics. The asymmetry
 * also produces a DC term, which the post-shaper DC blocker removes.
 *
 * Before the shaper sits a drive-linked smoothing lowpass. A static curve
 * driven by bright registrations puts the 8-16 kHz drawbar partials right
 * at saturation alongside the fundamentals; the intermodulation and
 * regenerated top-octave density that produces reads as metallic at high
 * gain. Real amp stages roll off highs before the gain stage for the same
 * reason. The smoothing corner is therefore open (18 kHz) at low drive and
 * tightens logarithmically to 2.5 kHz at full drive, so clean settings keep
 * their top partials untouched while a driven bright registration gets
 * progressively gentler into the curve.
 *
 * A tone filter is included because saturation generates harmonics all
 * the way to Nyquist, even after the oversampler's anti-aliasing filter:
 * unmanaged, that reads as fizz on bright registrations and splats the
 * key-click/percussion transients. One gentle one-pole lowpass after the
 * shaper (1.2 kHz dark ... 18 kHz open) tames it the way an amp's treble
 * rolloff and, ultimately, the speaker do. It is not resonance-shaped;
 * keep it simple.
 *
 * All four oversampling ratios (1x/2x/4x/8x) are preallocated, so the
 * ratio can be switched at runtime without allocating. process() never
 * allocates and never throws: blocks larger than the oversamplers'
 * max_frames are processed in chunks. When disabled, process() leaves
 * the buffer bit-for-bit unchanged (its DC/tone state merely tracks the
 * input so re-enabling does not start from a stale zero state).
 *
 * Not thread-safe except for the parameter setters (atomics): process()
 * must run on a single audio thread.
 */
class distortion
{
public:
    // sampleRate > 0 and maxBlock > 0 are required; oversampling is
    // snapped to the nearest supported ratio (1, 2, 4 or 8).
    distortion(double sampleRate, size_t maxBlock, int oversampling = 4);

    distortion(const distortion&) = delete;
    distortion& operator=(const distortion&) = delete;

    void setEnabled(bool enabled);
    bool isEnabled() const;

    void setDrive(float drive);    // 0..1 -> pre-gain 0..+30 dB
    void setTone(float tone);      // 0..1 -> post-shaper lowpass, dark..open
    void setOutput(float output);  // 0..1 -> output level (after makeup)
    void setOversampling(int factor);
    int oversampling() const;

    void setSampleRate(double sampleRate);

    void reset();

    // Mono, in place. `frames` may exceed the maxBlock passed to the ctor.
    void process(float* buffer, size_t frames);

private:
    static constexpr float kNegativeSaturation = 0.85f;
    static constexpr float kDriveRangeDb = 30.0f;
    // Partial loudness makeup as drive rises: output /= 1 + k * drive.
    // Tuned so a full-scale-ish sine stays within a few dB across the
    // drive sweep; the output knob remains the user's level control.
    static constexpr float kMakeupPerDrive = 1.5f;
    static constexpr double kDcCornerHz = 5.0;
    static constexpr double kToneDarkHz = 1200.0;
    static constexpr double kToneOpenHz = 18000.0;
    static constexpr double kSmoothingSec = 0.020; // parameter smoothing time
    // Drive-linked pre-shaper smoothing (see class comment).
    static constexpr double kPreSmoothOpenHz = 18000.0;
    static constexpr double kPreSmoothFullHz = 2500.0;
    static constexpr float kPreSmoothDriveStart = 0.25f;

    static float clamp01(float value) noexcept;
    static int factorIndex(int factor) noexcept; // 1,2,4,8 -> 0,1,2,3
    static int indexFactor(int index) noexcept;
    static float driveGainFor(float drive) noexcept;
    static float makeupFor(float drive) noexcept;
    // One-pole coefficient for the pre-shaper smoothing corner at `drive`.
    static float preSmoothingCoeffFor(float drive, double fs) noexcept;
    // Asymmetric soft clip (see class comment). u is pre-gained input.
    static float waveshape(float u) noexcept;

    std::atomic<double> sampleRate_;
    std::atomic<bool> enabled_{false};
    std::atomic<float> drive_{0.35f};
    std::atomic<float> tone_{0.7f};
    std::atomic<float> output_{0.8f};
    std::atomic<int> oversampling_{4};

    std::array<std::unique_ptr<oversampler<float>>, 4> oversamplers_;
    int activeOversampler_ = -1; // audio-thread only; index into oversamplers_

    // Smoothed parameter state (audio-thread only).
    float driveGain_ = 1.0f;
    float outputGain_ = 1.0f;
    float toneCoeff_ = 1.0f;
    float preSmoothCoeff_ = 1.0f;
    float preSmoothState_ = 0.0f;

    // DC blocker / tone filter state (audio-thread only).
    float dcPrevIn_ = 0.0f;
    float dcPrevOut_ = 0.0f;
    float toneState_ = 0.0f;
};
