#pragma once

#include <array>
#include <atomic>
#include <cstddef>

/**
 * Loudspeaker simulation as a small IIR biquad cascade — an easier
 * stand-in for a captured speaker impulse response (long FIR): a handful
 * of RBJ sections approximating a typical 12" speaker's measured
 * response, with negligible CPU, state and group delay (a few samples,
 * unlike the distortion's ~46-sample oversampler). Named "speaker"
 * rather than "cabinet": it is not a guitar-cab IR, and in this chain
 * the Leslie is the cabinet; this stage is the fixed speaker response
 * between the amp (distortion) and the Leslie.
 *
 * Voicing (fixed, organ-appropriate rather than guitar-aggressive):
 *
 *   1. Butterworth highpass, 25 Hz      — cone LF rolloff / thump guard;
 *                                         (pedal-range fundamentals survive)
 *   2. Peaking +2.5 dB @ 95 Hz, Q = 1   — cone resonance warmth
 *   3. Peaking -2 dB @ 2.8 kHz, Q = 0.8 — cone shadow dip
 *   4. Butterworth lowpass 5.5 kHz x2   — steep HF cutoff (24 dB/oct),
 *                                         the main speaker fizz tamer
 *
 * Placement is mono, after distortion and before the Leslie
 * (amp -> speaker -> rotating speaker). Note the Leslie simulator
 * already models its own horn/drum speakers and angle-dependent horn
 * tone, so with the Leslie on this stage is an extra colour rather
 * than a missing piece; its clearest role is with the Leslie off,
 * where the chain otherwise has no speaker at all. It is therefore
 * bypassable and off by default. When disabled, process() leaves the
 * buffer bit-for-bit unchanged.
 *
 * process() never allocates. Parameter setters are thread-safe
 * (atomics); process() itself must run on a single audio thread.
 */
class speaker_simulator
{
public:
    explicit speaker_simulator(double sampleRate);

    speaker_simulator(const speaker_simulator&) = delete;
    speaker_simulator& operator=(const speaker_simulator&) = delete;

    void setEnabled(bool enabled);
    bool isEnabled() const;

    void setSampleRate(double sampleRate);

    void reset();

    // Mono, in place.
    void process(float* buffer, size_t frames);

private:
    struct Biquad {
        float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
        float x1 = 0.0f, x2 = 0.0f, y1 = 0.0f, y2 = 0.0f;

        void reset() noexcept { x1 = x2 = y1 = y2 = 0.0f; }
        float process(float x) noexcept
        {
            const float y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = x;
            y2 = y1; y1 = y;
            return y;
        }
        void setHighpass(double fc, double fs, double q);
        void setLowpass(double fc, double fs, double q);
        void setPeaking(double fc, double fs, double gainDb, double q);
    };

    void design(double sampleRate);

    std::atomic<double> sampleRate_;
    std::atomic<bool> enabled_{false};
    double designedForRate_ = 0.0; // audio-thread only
    std::array<Biquad, 5> sections_;
};
