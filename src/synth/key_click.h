#ifndef TONEWHEEL_KEY_CLICK_H
#define TONEWHEEL_KEY_CLICK_H

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace tonewheel {

// Hammond key-start (and softer key-release) click: a few-ms burst of
// band-passed noise per key press, rendered on the fly by a small voice
// pool. Generating the noise per sample (instead of playing back a noise
// sample from a circular buffer) avoids the loop seam -- a wrap mid-burst
// would pop louder than the click itself -- and is sample-rate independent.
// Each trigger randomizes gain, decay time, filter cutoffs and onset delay
// (a fraction of a ms), so repeated clicks and chords smear naturally
// instead of repeating one identical tick. The decay is exponential, not a
// hard gate: cutting a burst at a fixed length would add a second click at
// the end of the first.
class KeyClick {
public:
    static constexpr float DEFAULT_LEVEL = 0.20f;  // 0..1; lowered after listening (0.35 was too loud)

    explicit KeyClick(double sampleRate);

    KeyClick(const KeyClick&) = delete;
    KeyClick& operator=(const KeyClick&) = delete;

    // Level 0..1 (0 = silent). Captured per trigger, so changes apply from
    // the next key press; no smoothing needed for a discrete transient.
    void setLevel(float level);
    void setSampleRate(double sampleRate);
    void reset();

    // Start a click. release=true gives the quieter, shorter key-up tick.
    void trigger(bool release);
    // Sum of all sounding voices for one sample; advances every voice.
    float nextSample();

private:
    static constexpr size_t MAX_VOICES = 16;         // round-robin pool (chords/glissando steal)
    static constexpr float RELEASE_GAIN = 0.35f;     // key-up click vs key-down
    static constexpr float RELEASE_TAU_SCALE = 0.75f;
    static constexpr uint32_t RNG_SEED = 0x9E3779B9u;  // xorshift32 state must stay nonzero

    struct Voice {
        bool active = false;
        int delaySamples = 0;       // randomized onset smear before the burst
        float envelope = 0.0f;      // exponential decay, 1 -> inaudible
        float decayPerSample = 0.0f;
        float gain = 0.0f;
        float hpCoeff = 0.0f;       // one-pole high-pass pole
        float lpCoeff = 0.0f;       // one-pole low-pass pole
        float hpPrevIn = 0.0f;
        float hpPrevOut = 0.0f;
        float lpState = 0.0f;
    };

    uint32_t nextRandomBits();
    float nextUniform();  // [0, 1)
    float randomInRange(float low, float high);

    double sampleRate_;
    std::atomic<float> level_{DEFAULT_LEVEL};
    uint32_t rngState_ = RNG_SEED;
    std::array<Voice, MAX_VOICES> voices_{};
    size_t nextVoice_ = 0;
};

} // namespace tonewheel

#endif // TONEWHEEL_KEY_CLICK_H
