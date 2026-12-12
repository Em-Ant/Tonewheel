#include "speaker.h"

#include <algorithm>
#include <cmath>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace {

double sampleRateOr44100(double sampleRate) noexcept
{
    return (sampleRate > 0.0 && std::isfinite(sampleRate)) ? sampleRate : 44100.0;
}

double clampCorner(double fc, double fs) noexcept
{
    return std::max(5.0, std::min(fc, 0.45 * fs));
}

} // namespace

void speaker_simulator::Biquad::setHighpass(double fc, double fs, double q)
{
    const double w0 = 2.0 * M_PI * clampCorner(fc, fs) / fs;
    const double cw = std::cos(w0);
    const double alpha = std::sin(w0) / (2.0 * q);
    const double a0 = 1.0 + alpha;

    b0 = static_cast<float>(((1.0 + cw) * 0.5) / a0);
    b1 = static_cast<float>((-(1.0 + cw)) / a0);
    b2 = b0;
    a1 = static_cast<float>((-2.0 * cw) / a0);
    a2 = static_cast<float>((1.0 - alpha) / a0);
}

void speaker_simulator::Biquad::setLowpass(double fc, double fs, double q)
{
    const double w0 = 2.0 * M_PI * clampCorner(fc, fs) / fs;
    const double cw = std::cos(w0);
    const double alpha = std::sin(w0) / (2.0 * q);
    const double a0 = 1.0 + alpha;

    b0 = static_cast<float>(((1.0 - cw) * 0.5) / a0);
    b1 = static_cast<float>((1.0 - cw) / a0);
    b2 = b0;
    a1 = static_cast<float>((-2.0 * cw) / a0);
    a2 = static_cast<float>((1.0 - alpha) / a0);
}

void speaker_simulator::Biquad::setPeaking(double fc, double fs, double gainDb, double q)
{
    const double w0 = 2.0 * M_PI * clampCorner(fc, fs) / fs;
    const double cw = std::cos(w0);
    const double alpha = std::sin(w0) / (2.0 * q);
    const double a = std::pow(10.0, gainDb / 40.0);
    const double a0 = 1.0 + alpha / a;

    b0 = static_cast<float>((1.0 + alpha * a) / a0);
    b1 = static_cast<float>((-2.0 * cw) / a0);
    b2 = static_cast<float>((1.0 - alpha * a) / a0);
    a1 = static_cast<float>((-2.0 * cw) / a0);
    a2 = static_cast<float>((1.0 - alpha / a) / a0);
}

speaker_simulator::speaker_simulator(double sampleRate)
    : sampleRate_(sampleRateOr44100(sampleRate))
{
    design(sampleRate_.load());
}

void speaker_simulator::setEnabled(bool enabled)
{
    enabled_.store(enabled);
}

bool speaker_simulator::isEnabled() const
{
    return enabled_.load();
}

void speaker_simulator::setSampleRate(double sampleRate)
{
    if (sampleRate > 0.0 && std::isfinite(sampleRate))
        sampleRate_.store(sampleRate);
}

void speaker_simulator::reset()
{
    for (auto& section : sections_)
        section.reset();
}

void speaker_simulator::process(float* buffer, size_t frames)
{
    if (buffer == nullptr || frames == 0 || !enabled_.load())
        return;

    // Redesign on the audio thread if the rate changed via setSampleRate().
    const double fs = sampleRate_.load();
    if (fs != designedForRate_)
        design(fs);

    for (size_t i = 0; i < frames; ++i)
    {
        float x = buffer[i];
        for (auto& section : sections_)
            x = section.process(x);
        buffer[i] = x;
    }
}

void speaker_simulator::design(double sampleRate)
{
    designedForRate_ = sampleRate;
    const double butterworthQ = 0.7071067811865476; // 1/sqrt(2)

    sections_[0].setHighpass(25.0, sampleRate, butterworthQ);
    sections_[1].setPeaking(95.0, sampleRate, 2.5, 1.0);
    sections_[2].setPeaking(2800.0, sampleRate, -2.0, 0.8);
    sections_[3].setLowpass(5500.0, sampleRate, butterworthQ);
    sections_[4].setLowpass(5500.0, sampleRate, butterworthQ); // cascade: 24 dB/oct
}
