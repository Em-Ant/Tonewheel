#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <vector>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/**
 * Polyphase FIR half-band oversampler / decimator.
 *
 * Ratio is limited to the powers of two 1x, 2x, 4x, 8x. A ratio of 2^k is built
 * by cascading k identical "2x" half-band stages, so the same filter prototype
 * is reused at every rate. Each stage is a linear-phase, Kaiser-windowed sinc
 * lowpass with its -6 dB point at fs/4 (a true half-band: every other tap is
 * exactly zero).
 *
 *   upsample():   x -> [zero-stuff] -> anti-imaging half-band (gain 2) -> hi-rate
 *   downsample(): hi-rate -> anti-aliasing half-band (gain 1) -> [drop] -> x
 *
 * The anti-imaging filter is the "smoothing" filter (it removes the spectral
 * images created by zero-stuffing); the anti-aliasing filter removes everything
 * above the base-rate Nyquist before the samples are decimated. Both share the
 * same coefficient set; only the passband gain differs (2 vs 1) so a round trip
 * is unity gain.
 *
 * Usage (real-time safe; nothing allocates after construction):
 *
 *   oversampler<float> os(4, 2, max_block);   // 4x, stereo, max block size
 *   ...
 *   os.upsample(input, frames);               // planar: input[ch*frames + i]
 *   float* hi = os.oversampled();             // stride = os.oversampled_stride()
 *   for (...) hi[ch*stride + i] = distort(hi[ch*stride + i]);
 *   os.downsample(output, frames);
 *
 * `input` and `output` may be the same buffer (in place).
 *
 * Not thread-safe: one instance belongs to one audio thread. upsample() /
 * downsample() throw std::invalid_argument when called with more frames than
 * max_frames, so real-time callers that cannot bound the block size must
 * chunk their calls to at most max_frames (see effects/distortion.cpp).
 */
template <typename T>
class oversampler
{
public:
    /**
     * @param factor       oversampling ratio: 1, 2, 4 or 8
     * @param num_channels number of channels (planar layout: ch * frames + i)
     * @param max_frames   maximum frames per channel passed to upsample()
     */
    oversampler(int factor, int num_channels, size_t max_frames)
        : factor_(factor),
          channels_(num_channels),
          max_frames_(max_frames),
          num_stages_(0),
          m_(0),
          two_(T(2))
    {
        if (num_channels <= 0)
            throw std::invalid_argument("oversampler: num_channels must be > 0");
        if (max_frames == 0)
            throw std::invalid_argument("oversampler: max_frames must be > 0");
        if (factor != 1 && factor != 2 && factor != 4 && factor != 8)
            throw std::invalid_argument("oversampler: factor must be 1, 2, 4 or 8");

        num_stages_ = (factor_ == 1) ? 0 : (factor_ == 2 ? 1 : factor_ == 4 ? 2 : 3);

        design_halfband();
        allocate();
    }

    int factor() const noexcept { return factor_; }
    int channels() const noexcept { return channels_; }
    size_t max_frames() const noexcept { return max_frames_; }

    /** Stride (samples per channel) of the internal oversampled buffer. */
    size_t oversampled_stride() const noexcept { return max_frames_ * static_cast<size_t>(factor_); }

    /** Pointer to the internal oversampled buffer (planar, see oversampled_stride()). */
    T* oversampled() noexcept { return buffers_.back().data(); }
    const T* oversampled() const noexcept { return buffers_.back().data(); }

    /**
     * Group delay of the up->distort->down path, in base-rate samples. Handy for
     * delay-compensating a parallel dry path.
     */
    double latency() const noexcept
    {
        if (factor_ == 1)
            return 0.0;
        double d = 0.0;
        for (int s = 0; s < num_stages_; ++s)
            d += static_cast<double>(taps_ / 2) / static_cast<double>(1 << (s + 1));
        return 2.0 * d; // up path + matching down path
    }

    /** Clear all filter state (keeps the allocation). */
    void reset() noexcept
    {
        for (auto &b : buffers_)
            std::fill(b.begin(), b.end(), T(0));
        std::fill(up_hist_.begin(), up_hist_.end(), T(0));
        std::fill(down_even_.begin(), down_even_.end(), T(0));
        std::fill(down_odd_.begin(), down_odd_.end(), T(0));
        std::fill(up_pos_.begin(), up_pos_.end(), size_t(0));
        std::fill(down_epos_.begin(), down_epos_.end(), size_t(0));
        std::fill(down_opos_.begin(), down_opos_.end(), size_t(0));
    }

    /**
     * Oversample `frames` samples per channel from `input` (planar). The result
     * is written to the internal buffer (oversampled()), planar with stride
     * oversampled_stride(); only the first frames*factor samples are valid.
     */
    void upsample(const T *input, size_t frames)
    {
        if (frames > max_frames_)
            throw std::invalid_argument("oversampler: frames exceeds max_frames");

        if (num_stages_ == 0)
        {
            T *dst = buffers_[0].data();
            for (int ch = 0; ch < channels_; ++ch)
                std::copy_n(input + static_cast<size_t>(ch) * frames,
                            frames, dst + static_cast<size_t>(ch) * max_frames_);
            return;
        }

        const T *src = input;
        size_t src_stride = frames; // input is tightly packed per channel
        size_t rate = 1;

        for (int s = 0; s < num_stages_; ++s)
        {
            T *dst = buffers_[s].data();
            const size_t dst_stride = max_frames_ * static_cast<size_t>(1 << (s + 1));
            const size_t n_in = frames * rate;

            for (int ch = 0; ch < channels_; ++ch)
                stage_up(src + static_cast<size_t>(ch) * src_stride,
                         dst + static_cast<size_t>(ch) * dst_stride,
                         n_in, s, ch);

            src = dst;
            src_stride = dst_stride;
            rate <<= 1;
        }
    }

    /**
     * Decimate the internal oversampled buffer back to `frames` samples per
     * channel, written to `output` (planar, tightly packed). `output` may alias
     * the buffer passed to upsample().
     */
    void downsample(T *output, size_t frames)
    {
        if (frames > max_frames_)
            throw std::invalid_argument("oversampler: frames exceeds max_frames");

        if (num_stages_ == 0)
        {
            const T *src = buffers_[0].data();
            for (int ch = 0; ch < channels_; ++ch)
                std::copy_n(src + static_cast<size_t>(ch) * max_frames_,
                            frames, output + static_cast<size_t>(ch) * frames);
            return;
        }

        const T *src = buffers_.back().data();
        size_t src_stride = max_frames_ * static_cast<size_t>(factor_);
        size_t rate = static_cast<size_t>(factor_); // src samples per channel / frames

        for (int s = num_stages_ - 1; s >= 0; --s)
        {
            const size_t n_out = frames * (rate >> 1);
            T *dst = (s == 0) ? output : buffers_[s - 1].data();
            const size_t dst_stride =
                (s == 0) ? frames : max_frames_ * static_cast<size_t>(1 << s);

            for (int ch = 0; ch < channels_; ++ch)
                stage_down(src + static_cast<size_t>(ch) * src_stride,
                           dst + static_cast<size_t>(ch) * dst_stride,
                           n_out, s, ch);

            src = dst;
            src_stride = dst_stride;
            rate >>= 1;
        }
    }

private:
    // Half-band prototype length (odd); each polyphase branch holds
    // (taps_ + 1) / 2 taps. taps_ = 63 -> 32-tap branches, ~90 dB stopband
    // with the Kaiser beta below. The odd branch is a single non-zero centre
    // tap (every other tap at an even offset from the centre is exactly
    // zero for a half-band sinc), so half its multiplications are by zero;
    // that is kept for symmetry with the even branch.
    static constexpr int taps_ = 63;

    int factor_;
    int channels_;
    size_t max_frames_;
    int num_stages_;
    int m_;          // samples per polyphase branch
    T two_;

    // Half-band prototype, split into even/odd polyphase branches (length m_).
    std::vector<T> he_;      // prototype, gain 1 (decimation)
    std::vector<T> ho_;
    std::vector<T> up_he_;   // 2 * prototype, gain 2 (interpolation)
    std::vector<T> up_ho_;

    // Per-stage scratch. buffers_[s] holds the 2^(s+1)-rate signal of stage s;
    // for factor 1 a single passthrough buffer is allocated.
    std::vector<std::vector<T>> buffers_;

    // Per (stage, channel) filter state.
    std::vector<T> up_hist_;       // interpolation input history
    std::vector<size_t> up_pos_;
    std::vector<T> down_even_;     // decimation even / odd phase histories
    std::vector<T> down_odd_;
    std::vector<size_t> down_epos_;
    std::vector<size_t> down_opos_;

    static double bessel_i0(double x) noexcept
    {
        // I0 via its power series; converges quickly for the beta values used here.
        double sum = 1.0;
        double term = 1.0;
        const double half = x / 2.0;
        for (int k = 1; k < 64; ++k)
        {
            term *= (half / k) * (half / k);
            sum += term;
            if (term < 1e-15 * sum)
                break;
        }
        return sum;
    }

    void design_halfband()
    {
        constexpr double fc = 0.25;   // cutoff at fs/4 -> half-band
        constexpr double beta = 9.0;  // Kaiser, ~90 dB stopband
        const int n = taps_;
        const int c = (n - 1) / 2;

        // Windowed sinc, padded to an even length so both polyphase branches
        // have the same number of taps.
        std::vector<double> h(n + 1, 0.0);
        const double i0beta = bessel_i0(beta);
        for (int i = 0; i < n; ++i)
        {
            const double x = static_cast<double>(i - c);
            const double sinc = (x == 0.0)
                                    ? 2.0 * fc
                                    : std::sin(2.0 * M_PI * fc * x) / (M_PI * x);
            const double t = 2.0 * static_cast<double>(i) / (n - 1) - 1.0;
            const double w = bessel_i0(beta * std::sqrt(std::max(0.0, 1.0 - t * t))) / i0beta;
            h[i] = sinc * w;
        }

        // Normalize so the prototype has unity DC gain (split evenly between
        // the two phases, giving 0.5 each).
        double sum = 0.0;
        for (int i = 0; i < n; ++i)
            sum += h[i];
        const double norm = 1.0 / sum;

        m_ = (n + 1) / 2;
        he_.assign(m_, T(0));
        ho_.assign(m_, T(0));
        up_he_.assign(m_, T(0));
        up_ho_.assign(m_, T(0));
        for (int j = 0; j < m_; ++j)
        {
            const T e = static_cast<T>(h[2 * j] * norm);
            const T o = static_cast<T>(h[2 * j + 1] * norm);
            he_[j] = e;
            ho_[j] = o;
            up_he_[j] = two_ * e;
            up_ho_[j] = two_ * o;
        }
    }

    void allocate()
    {
        const size_t num_stages = static_cast<size_t>(num_stages_ == 0 ? 1 : num_stages_);
        buffers_.resize(num_stages);
        for (size_t s = 0; s < num_stages; ++s)
        {
            const size_t rate = (num_stages_ == 0) ? 1 : (size_t(1) << (s + 1));
            buffers_[s].assign(static_cast<size_t>(channels_) * max_frames_ * rate, T(0));
        }

        const size_t states = num_stages * static_cast<size_t>(channels_);
        up_hist_.assign(states * static_cast<size_t>(m_), T(0));
        down_even_.assign(states * static_cast<size_t>(m_), T(0));
        down_odd_.assign(states * static_cast<size_t>(m_), T(0));
        up_pos_.assign(states, 0);
        down_epos_.assign(states, 0);
        down_opos_.assign(states, 0);
    }

    // One 2x interpolation stage for a single channel. `src`/`dst` already point
    // at the channel's first sample; the caller applies the planar stride.
    void stage_up(const T *src, T *dst, size_t n_in, int stage, int ch) noexcept
    {
        const size_t state = static_cast<size_t>(stage) * static_cast<size_t>(channels_) +
                             static_cast<size_t>(ch);
        T *ring = up_hist_.data() + state * static_cast<size_t>(m_);
        size_t pos = up_pos_[state];

        for (size_t i = 0; i < n_in; ++i)
        {
            ring[pos] = src[i];

            T ye = T(0);
            T yo = T(0);
            size_t idx = pos;
            for (int j = 0; j < m_; ++j)
            {
                const T x = ring[idx];
                ye += up_he_[j] * x;
                yo += up_ho_[j] * x;
                idx = (idx == 0) ? static_cast<size_t>(m_ - 1) : idx - 1;
            }
            dst[2 * i] = ye;
            dst[2 * i + 1] = yo;

            pos = (pos + 1 == static_cast<size_t>(m_)) ? 0 : pos + 1;
        }
        up_pos_[state] = pos;
    }

    // One 2x decimation stage for a single channel. `src`/`dst` already point at
    // the channel's first sample; the caller applies the planar stride.
    void stage_down(const T *src, T *dst, size_t n_out, int stage, int ch) noexcept
    {
        const size_t state = static_cast<size_t>(stage) * static_cast<size_t>(channels_) +
                             static_cast<size_t>(ch);
        T *even = down_even_.data() + state * static_cast<size_t>(m_);
        T *odd = down_odd_.data() + state * static_cast<size_t>(m_);
        size_t ew = down_epos_[state];
        size_t ow = down_opos_[state];

        for (size_t i = 0; i < n_out; ++i)
        {
            // y[n] = sum he[j]*E[n-j] + sum ho[j]*O[n-j-1]
            even[ew] = src[2 * i];

            T ye = T(0);
            size_t idx = ew;
            for (int j = 0; j < m_; ++j)
            {
                ye += he_[j] * even[idx];
                idx = (idx == 0) ? static_cast<size_t>(m_ - 1) : idx - 1;
            }

            T yo = T(0);
            idx = (ow == 0) ? static_cast<size_t>(m_ - 1) : ow - 1;
            for (int j = 0; j < m_; ++j)
            {
                yo += ho_[j] * odd[idx];
                idx = (idx == 0) ? static_cast<size_t>(m_ - 1) : idx - 1;
            }

            odd[ow] = src[2 * i + 1];
            dst[i] = ye + yo;

            ew = (ew + 1 == static_cast<size_t>(m_)) ? 0 : ew + 1;
            ow = (ow + 1 == static_cast<size_t>(m_)) ? 0 : ow + 1;
        }
        down_epos_[state] = ew;
        down_opos_[state] = ow;
    }
};
