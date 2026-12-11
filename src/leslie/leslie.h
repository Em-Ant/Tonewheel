#ifndef LESLIE_H
#define LESLIE_H

#include <atomic>
#include <cmath>
#include <memory>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// Use the existing circular_buffer - declare it here
template <typename T>
class circular_buffer;

// Simple one-pole filter for crossover
class one_pole_filter
{
private:
    double b0 = 1.0, bz = 0.0, a1 = 0.0; // y = b0·x + bz·x1 + a1·y1
    double x1 = 0.0, y1 = 0.0;

public:
    one_pole_filter() : b0(1.0), bz(0.0), a1(0.0), x1(0.0), y1(0.0) {}

    void set_lowpass(double fc, double fs)
    {
        double g = std::exp(-2.0 * M_PI * fc / fs);
        b0 = 1.0 - g; bz = 0.0; a1 = g;
        x1 = y1 = 0.0;
    }

    void set_highpass(double fc, double fs)
    {
        double g = std::exp(-2.0 * M_PI * fc / fs);
        b0 = (1.0 + g) / 2.0; bz = -b0; a1 = g;
        x1 = y1 = 0.0;
    }

    double process(double x)
    {
        double y = b0 * x + bz * x1 + a1 * y1;
        x1 = x; y1 = y;
        return y;
    }
};

// Second-order (biquad) lowpass, RBJ cookbook. The one-pole above cannot place a
// -3 dB corner near 12 kHz at 44.1/48 kHz (its response saturates around 5-6 kHz),
// so the angle-dependent horn tone filter uses this instead.
class biquad_filter
{
private:
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;

public:
    void set_lowpass(double fc, double fs)
    {
        constexpr double q = 0.7071067811865476; // 1/sqrt(2), Butterworth
        double w0 = 2.0 * M_PI * fc / fs;
        double cw = std::cos(w0);
        double sw = std::sin(w0);
        double alpha = sw / (2.0 * q);
        double a0 = 1.0 + alpha;

        b0 = ((1.0 - cw) / 2.0) / a0;
        b1 = (1.0 - cw) / a0;
        b2 = b0;
        a1 = (-2.0 * cw) / a0;
        a2 = (1.0 - alpha) / a0;
        // State is left intact: the cutoff is swept continuously.
    }

    double process(double x)
    {
        double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = x;
        y2 = y1; y1 = y;
        return y;
    }
};

class leslie_simulator
{
private:
    double sample_rate;

    // Physical parameters
    double horn_radius;
    double drum_radius;
    double mic_distance;
    double mic_angle;
    double mic_angle_left;   // Left microphone angle
    double mic_angle_right;  // Right microphone angle
    double stereo_width;     // Stereo width factor (0.0 = mono, 1.0 = wide)

    // Rotation state
    double current_horn_angle;
    double current_drum_angle;
    double current_horn_speed; // rad/s
    double current_drum_speed; // rad/s
    // Target speeds are written from the MIDI thread and read on the audio
    // thread, so they must be atomic (current speeds are audio-thread only).
    std::atomic<double> target_horn_speed; // rad/s
    std::atomic<double> target_drum_speed; // rad/s
    double accel_time;         // seconds
    double decel_time;         // seconds

    // Audio processing
    std::unique_ptr<circular_buffer<double>> horn_delay;
    std::unique_ptr<circular_buffer<double>> drum_delay;

    one_pole_filter horn_highpass;
    one_pole_filter drum_lowpass;

    double horn_crossover_freq;
    double drum_crossover_freq;

    // Per-channel horn tone filters (each mic has its own propagation filter)
    biquad_filter horn_tone_l;
    biquad_filter horn_tone_r;

    // Tone filter parameters (you can make these configurable later)
    double min_horn_cutoff = 3000.0;  // Hz when horn faces cabinet
    double max_horn_cutoff = 12000.0; // Hz when horn faces mic

    // Cabinet early reflections. Each tap follows a source -> reflection point ->
    // mic path, so it inherits its own Doppler shift from the rotation; summing a
    // few of them gives the "chorus" richness of multiple reflected paths.
    struct reflection_point
    {
        double angle;    // reflection point angle in the horizontal plane (rad)
        double distance; // reflection point distance from the cabinet centre (m)
        double gain;     // linear gain of this reflected path
    };
    static constexpr int num_reflections = 3;
    reflection_point reflections[num_reflections];

    size_t delay_buffer_size = 0; // current delay-line capacity in samples

    // Physics update
    double calculate_distance(
        double angle, double radius, double mic_dist, double mic_ang) const;
    double apply_tone_filter(double input, double angle, double mic_ang, biquad_filter &filter);

    void init_reflections();
    void resize_delay_buffers();
    size_t max_delay_samples() const;
    double reflection_output(const circular_buffer<double> &line,
                             double source_angle, double source_radius,
                             double mic_ang) const;

public:
    leslie_simulator(double sample_rate);

    void set_leslie_122_preset();
    void set_physical_parameters(double horn_radius, double drum_radius,
                                 double mic_dist, double mic_angle);
    void set_stereo_width(double width);  // 0.0 = mono, 1.0 = maximum stereo
    void set_fixed_speeds(double horn_rpm, double drum_rpm);
    void stop();

    void process(const double *input, double *output_left, double *output_right, size_t n_samples);
};

#endif // LESLIE_H
