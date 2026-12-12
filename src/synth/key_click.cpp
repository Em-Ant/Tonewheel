#include "key_click.h"

#include <algorithm>
#include <cmath>

namespace tonewheel {
namespace {

// Burst shape. Neither raw white noise (a harsh hiss fizzing to Nyquist,
// painful through the Leslie horn) nor brown noise (a low thud with no
// tick) matches a Hammond contact click, which concentrates in roughly
// 1-6 kHz. One-pole high-pass + low-pass on white noise gives that band
// with a gentle skirt; the exponential envelope (tau ~0.6-1.1 ms, so the
// burst is inaudible by ~4-8 ms) does the rest. Cutoffs and tau are
// jittered per trigger below.
constexpr double TWO_PI = 6.283185307179586;

// Peak gain at level 1, in the synth's pre-normalization units (one full
// drawbar wheel is 0.8), before the band-pass. Calibrated against a
// single-note offline render (jazz registration, volume 0.8): at the
// default level (0.20) the click peaks at roughly 0.16x the note's steady
// peak (0.35 measured 0.28 and was judged too loud by ear).
constexpr float MAX_GAIN = 6.0f;
constexpr float MIN_GAIN_JITTER = 0.72f;
constexpr float MAX_GAIN_JITTER = 1.12f;
constexpr float MIN_TAU_MS = 0.55f;
constexpr float MAX_TAU_MS = 1.15f;
constexpr float MIN_HP_HZ = 900.0f;
constexpr float MAX_HP_HZ = 1500.0f;
constexpr float MIN_LP_HZ = 4500.0f;
constexpr float MAX_LP_HZ = 7000.0f;
constexpr float MAX_ONSET_JITTER_MS = 0.4f;
constexpr float RELEASE_ONSET_JITTER_MS = 0.2f;
constexpr float END_ENVELOPE = 0.001f;  // -60 dB: stop without an audible cut

} // namespace

KeyClick::KeyClick(double sampleRate)
    : sampleRate_(sampleRate > 0.0 ? sampleRate : 44100.0) {}

void KeyClick::setLevel(float level) {
    level_.store(std::max(0.0f, std::min(1.0f, level)));
}

void KeyClick::setSampleRate(double sampleRate) {
    if (sampleRate > 0.0) {
        sampleRate_ = sampleRate;
    }
}

void KeyClick::reset() {
    voices_.fill(Voice{});
    nextVoice_ = 0;
    rngState_ = RNG_SEED;
}

uint32_t KeyClick::nextRandomBits() {
    // xorshift32: realtime-cheap, no libc rand() lock or shared global state.
    uint32_t x = rngState_;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rngState_ = x;
    return x;
}

float KeyClick::nextUniform() {
    return static_cast<float>(nextRandomBits() >> 8) * (1.0f / 16777216.0f);
}

float KeyClick::randomInRange(float low, float high) {
    return low + (high - low) * nextUniform();
}

void KeyClick::trigger(bool release) {
    const float level = level_.load();
    if (level <= 0.0f) {
        return;
    }

    Voice& voice = voices_[nextVoice_];
    nextVoice_ = (nextVoice_ + 1) % voices_.size();  // steal oldest on overflow

    const float gainJitter = randomInRange(MIN_GAIN_JITTER, MAX_GAIN_JITTER);
    float tauMs = randomInRange(MIN_TAU_MS, MAX_TAU_MS);
    if (release) {
        tauMs *= RELEASE_TAU_SCALE;
    }
    const float hpHz = std::min(randomInRange(MIN_HP_HZ, MAX_HP_HZ),
                                static_cast<float>(0.45 * sampleRate_));
    const float lpHz = std::min(randomInRange(MIN_LP_HZ, MAX_LP_HZ),
                                static_cast<float>(0.45 * sampleRate_));
    const float onsetJitterMs =
        release ? RELEASE_ONSET_JITTER_MS : MAX_ONSET_JITTER_MS;

    voice.gain = level * MAX_GAIN * gainJitter * (release ? RELEASE_GAIN : 1.0f);
    voice.decayPerSample =
        static_cast<float>(std::exp(-1.0 / ((tauMs / 1000.0) * sampleRate_)));
    voice.hpCoeff =
        static_cast<float>(std::exp(-TWO_PI * hpHz / sampleRate_));
    voice.lpCoeff =
        static_cast<float>(std::exp(-TWO_PI * lpHz / sampleRate_));
    voice.delaySamples = static_cast<int>(
        nextUniform() * onsetJitterMs / 1000.0 * sampleRate_);
    voice.hpPrevIn = 0.0f;
    voice.hpPrevOut = 0.0f;
    voice.lpState = 0.0f;
    voice.envelope = 1.0f;
    voice.active = true;
}

float KeyClick::nextSample() {
    float sum = 0.0f;
    for (Voice& voice : voices_) {
        if (!voice.active) {
            continue;
        }
        if (voice.delaySamples > 0) {
            --voice.delaySamples;
            continue;
        }

        const float white = 2.0f * nextUniform() - 1.0f;
        // One-pole high-pass (DC-blocker form), then one-pole low-pass.
        const float hp = voice.hpCoeff * (voice.hpPrevOut + white - voice.hpPrevIn);
        voice.hpPrevIn = white;
        voice.hpPrevOut = hp;
        voice.lpState += (1.0f - voice.lpCoeff) * (hp - voice.lpState);

        sum += voice.gain * voice.envelope * voice.lpState;
        voice.envelope *= voice.decayPerSample;
        if (voice.envelope < END_ENVELOPE) {
            voice.envelope = 0.0f;
            voice.active = false;
        }
    }
    return sum;
}

} // namespace tonewheel
