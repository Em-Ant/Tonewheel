#include "distortion.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace {

double sampleRateOr44100(double sampleRate) noexcept
{
    return (sampleRate > 0.0 && std::isfinite(sampleRate)) ? sampleRate : 44100.0;
}

} // namespace

distortion::distortion(double sampleRate, size_t maxBlock, int oversampling)
    : sampleRate_(sampleRateOr44100(sampleRate))
{
    if (maxBlock == 0)
        throw std::invalid_argument("distortion: maxBlock must be > 0");

    for (int i = 0; i < 4; ++i)
        oversamplers_[i] = std::make_unique<oversampler<float>>(indexFactor(i), 1, maxBlock);
    oversampling_.store(indexFactor(factorIndex(oversampling)));

    const double fs = sampleRate_.load();
    driveGain_ = driveGainFor(drive_.load());
    outputGain_ = output_.load() * makeupFor(drive_.load());
    const double fc = std::exp(std::log(kToneDarkHz) +
                               tone_.load() * (std::log(kToneOpenHz) - std::log(kToneDarkHz)));
    toneCoeff_ = static_cast<float>(1.0 - std::exp(-2.0 * M_PI * fc / fs));
    preSmoothCoeff_ = preSmoothingCoeffFor(drive_.load(), fs);
}

void distortion::setEnabled(bool enabled)
{
    enabled_.store(enabled);
}

bool distortion::isEnabled() const
{
    return enabled_.load();
}

void distortion::setDrive(float drive)
{
    if (std::isfinite(drive))
        drive_.store(clamp01(drive));
}

void distortion::setTone(float tone)
{
    if (std::isfinite(tone))
        tone_.store(clamp01(tone));
}

void distortion::setOutput(float output)
{
    if (std::isfinite(output))
        output_.store(clamp01(output));
}

void distortion::setOversampling(int factor)
{
    oversampling_.store(indexFactor(factorIndex(factor)));
}

int distortion::oversampling() const
{
    return oversampling_.load();
}

void distortion::setSampleRate(double sampleRate)
{
    if (sampleRate > 0.0 && std::isfinite(sampleRate))
        sampleRate_.store(sampleRate);
}

void distortion::reset()
{
    for (auto& os : oversamplers_)
        os->reset();
    activeOversampler_ = -1;

    dcPrevIn_ = 0.0f;
    dcPrevOut_ = 0.0f;
    toneState_ = 0.0f;
    preSmoothState_ = 0.0f;

    const double fs = sampleRate_.load();
    const float drive = drive_.load();
    driveGain_ = driveGainFor(drive);
    outputGain_ = output_.load() * makeupFor(drive);
    const double fc = std::exp(std::log(kToneDarkHz) +
                               tone_.load() * (std::log(kToneOpenHz) - std::log(kToneDarkHz)));
    toneCoeff_ = static_cast<float>(1.0 - std::exp(-2.0 * M_PI * fc / fs));
    preSmoothCoeff_ = preSmoothingCoeffFor(drive, fs);
}

void distortion::process(float* buffer, size_t frames)
{
    if (buffer == nullptr || frames == 0)
        return;

    const double fs = sampleRate_.load();
    const float drive = drive_.load();
    const float driveGainTarget = driveGainFor(drive);
    const float outputGainTarget = output_.load() * makeupFor(drive);
    const double toneParam = static_cast<double>(tone_.load());
    const double toneFc = std::exp(std::log(kToneDarkHz) +
                                   toneParam * (std::log(kToneOpenHz) - std::log(kToneDarkHz)));
    const float toneCoeffTarget = static_cast<float>(1.0 - std::exp(-2.0 * M_PI * toneFc / fs));
    const float dcR = static_cast<float>(std::exp(-2.0 * M_PI * kDcCornerHz / fs));
    const float alphaBase = static_cast<float>(1.0 - std::exp(-1.0 / (kSmoothingSec * fs)));
    const float preSmoothCoeffTarget = preSmoothingCoeffFor(drive, fs);

    if (!enabled_.load())
    {
        // Bit-exact bypass: the buffer is never written. The DC/tone
        // state tracks the input (read-only) so enabling later does not
        // start from a stale zero state and thump.
        for (size_t i = 0; i < frames; ++i)
        {
            const float x = buffer[i];
            const float y = x - dcPrevIn_ + dcR * dcPrevOut_;
            dcPrevIn_ = x;
            dcPrevOut_ = y;
            toneCoeff_ += (toneCoeffTarget - toneCoeff_) * alphaBase;
            toneState_ += toneCoeff_ * (y - toneState_);
            driveGain_ += (driveGainTarget - driveGain_) * alphaBase;
            outputGain_ += (outputGainTarget - outputGain_) * alphaBase;
            preSmoothCoeff_ += (preSmoothCoeffTarget - preSmoothCoeff_) * alphaBase;
            preSmoothState_ += preSmoothCoeff_ * (x - preSmoothState_);
        }
        return;
    }

    const int index = factorIndex(oversampling_.load());
    if (index != activeOversampler_)
    {
        // Ratio changed: drop the stale filter tail of the new instance
        // rather than ringing its history into the output.
        oversamplers_[index]->reset();
        activeOversampler_ = index;
    }
    oversampler<float>& os = *oversamplers_[index];
    const int factor = indexFactor(index);
    const float alphaHi = static_cast<float>(
        1.0 - std::exp(-1.0 / (kSmoothingSec * fs * static_cast<double>(factor))));

    // Drive-linked pre-smoothing at base rate: keep bright partials from
    // hammering the shaper at high gain (metallic intermodulation), while
    // leaving the top end alone at low drive. See class comment.
    for (size_t i = 0; i < frames; ++i)
    {
        preSmoothCoeff_ += (preSmoothCoeffTarget - preSmoothCoeff_) * alphaBase;
        preSmoothState_ += preSmoothCoeff_ * (buffer[i] - preSmoothState_);
        buffer[i] = preSmoothState_;
    }

    // Chunk so an oversized block (RtAudio can hand back more frames
    // than requested) never reaches the oversampler's throwing path.
    const size_t maxChunk = os.max_frames();
    for (size_t offset = 0; offset < frames;)
    {
        const size_t chunk = std::min(maxChunk, frames - offset);

        os.upsample(buffer + offset, chunk);
        float* hi = os.oversampled();
        const size_t hiCount = chunk * static_cast<size_t>(factor);
        for (size_t i = 0; i < hiCount; ++i)
        {
            driveGain_ += (driveGainTarget - driveGain_) * alphaHi;
            hi[i] = waveshape(driveGain_ * hi[i]);
        }
        os.downsample(buffer + offset, chunk);

        offset += chunk;
    }

    for (size_t i = 0; i < frames; ++i)
    {
        const float x = buffer[i];

        // DC block: the asymmetric curve generates a DC term.
        const float y = x - dcPrevIn_ + dcR * dcPrevOut_;
        dcPrevIn_ = x;
        dcPrevOut_ = y;

        // Tone: one-pole lowpass, coefficient smoothed to avoid zipper.
        toneCoeff_ += (toneCoeffTarget - toneCoeff_) * alphaBase;
        toneState_ += toneCoeff_ * (y - toneState_);

        outputGain_ += (outputGainTarget - outputGain_) * alphaBase;
        buffer[i] = toneState_ * outputGain_;
    }
}

float distortion::clamp01(float value) noexcept
{
    return std::max(0.0f, std::min(1.0f, value));
}

int distortion::factorIndex(int factor) noexcept
{
    if (factor <= 2)
        return (factor <= 1) ? 0 : 1;
    return (factor <= 4) ? 2 : 3;
}

int distortion::indexFactor(int index) noexcept
{
    return 1 << index;
}

float distortion::driveGainFor(float drive) noexcept
{
    // 0 dB at drive 0, +30 dB at drive 1 (log taper, like a gain pot).
    return std::pow(10.0f, kDriveRangeDb * clamp01(drive) / 20.0f);
}

float distortion::makeupFor(float drive) noexcept
{
    return 1.0f / (1.0f + kMakeupPerDrive * clamp01(drive));
}

float distortion::preSmoothingCoeffFor(float drive, double fs) noexcept
{
    // Open (18 kHz) up to kPreSmoothDriveStart, then log-tighten to
    // kPreSmoothFullHz at full drive.
    const float t = std::max(0.0f, std::min(1.0f,
        (clamp01(drive) - kPreSmoothDriveStart) / (1.0f - kPreSmoothDriveStart)));
    const double fc = std::exp(std::log(kPreSmoothOpenHz) +
                               static_cast<double>(t) *
                                   (std::log(kPreSmoothFullHz) - std::log(kPreSmoothOpenHz)));
    return static_cast<float>(1.0 - std::exp(-2.0 * M_PI * fc / fs));
}

float distortion::waveshape(float u) noexcept
{
    if (u >= 0.0f)
        return std::tanh(u);
    return kNegativeSaturation * std::tanh(u / kNegativeSaturation);
}
