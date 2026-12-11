#include "leslie.h"
#include "../utils/circular_buffer.h"
#include <algorithm>
#include <cmath>

constexpr double SPEED_OF_SOUND = 343.0;

leslie_simulator::leslie_simulator(double sample_rate)
    : sample_rate(sample_rate),
      horn_radius(0.12),
      drum_radius(0.18),
      mic_distance(0.5),
      mic_angle(M_PI / 6),
      mic_angle_left(M_PI / 4),
      mic_angle_right(-M_PI / 4),
      stereo_width(0.7),
      current_horn_angle(0.0),
      current_drum_angle(0.0),
      current_horn_speed(0.0),
      current_drum_speed(0.0),
      target_horn_speed(0.0),
      target_drum_speed(0.0),
      accel_time(1.8),
      decel_time(2.5),
      horn_crossover_freq(800.0),
      drum_crossover_freq(800.0)
{
    init_reflections();

    // Size the delay lines from the geometry (direct path + reflection taps) so
    // read_at never runs past the end, including at 96/192 kHz.
    resize_delay_buffers();

    set_leslie_122_preset();

    // Initialize microphone angles based on stereo width
    set_stereo_width(stereo_width);

    // Initialize crossover filters
    horn_highpass.set_highpass(horn_crossover_freq, sample_rate);
    drum_lowpass.set_lowpass(drum_crossover_freq, sample_rate);
}

void leslie_simulator::set_leslie_122_preset()
{
    horn_radius = 0.12;
    drum_radius = 0.18;
    mic_distance = 0.5;
    mic_angle = M_PI / 6;
}

void leslie_simulator::set_physical_parameters(double horn_radius, double drum_radius,
                                               double mic_dist, double mic_angle)
{
    this->horn_radius = horn_radius;
    this->drum_radius = drum_radius;
    this->mic_distance = mic_dist;
    this->mic_angle = mic_angle;

    // mic_angle changed, so the left/right mic angles (derived from it) must be
    // recomputed; otherwise they stay stale until the next set_stereo_width().
    set_stereo_width(stereo_width);

    // Geometry changed: make sure the delay lines still fit every tap.
    resize_delay_buffers();
}

void leslie_simulator::init_reflections()
{
    // Reflection points spread around the rear/sides of the cabinet. Paths are
    // always longer than the direct path, and each sweeps differently with the
    // rotation, so the taps de-correlate instead of just comb-filtering.
    // Gains halved from the original 0.30/0.20/0.12: at full strength the
    // (largely common-mode) reflected paths wash out the direct rotating
    // stereo image and read as a diffuse chorus effect.
    reflections[0] = { 5.0 * M_PI / 6.0, 0.95, 0.15 };  // 150 deg, left-rear wall
    reflections[1] = {-5.0 * M_PI / 6.0, 0.95, 0.10 };  // 210 deg, right-rear wall
    reflections[2] = { M_PI,             1.05, 0.06 };  // 180 deg, back wall
}

size_t leslie_simulator::max_delay_samples() const
{
    double max_source_radius = std::max(horn_radius, drum_radius);
    double max_path = mic_distance + max_source_radius; // direct path

    for (int k = 0; k < num_reflections; ++k)
    {
        // Upper bound from the triangle inequality for source -> reflection -> mic.
        double leg_source = reflections[k].distance + max_source_radius;
        double leg_mic = reflections[k].distance + mic_distance;
        max_path = std::max(max_path, leg_source + leg_mic);
    }

    return static_cast<size_t>(std::ceil(max_path / SPEED_OF_SOUND * sample_rate)) + 4;
}

void leslie_simulator::resize_delay_buffers()
{
    size_t needed = max_delay_samples();
    if (needed == delay_buffer_size)
        return;

    delay_buffer_size = needed;
    horn_delay.reset(new circular_buffer<double>(needed));
    drum_delay.reset(new circular_buffer<double>(needed));
}

double leslie_simulator::reflection_output(const circular_buffer<double> &line,
                                           double source_angle, double source_radius,
                                           double mic_ang) const
{
    double sum = 0.0;

    for (int k = 0; k < num_reflections; ++k)
    {
        double leg_source = calculate_distance(source_angle, source_radius,
                                               reflections[k].distance, reflections[k].angle);
        double leg_mic = calculate_distance(reflections[k].angle, reflections[k].distance,
                                            mic_distance, mic_ang);
        double delay_samples = (leg_source + leg_mic) / SPEED_OF_SOUND * sample_rate;
        sum += reflections[k].gain * line.read_at(delay_samples);
    }

    return sum;
}

void leslie_simulator::set_stereo_width(double width)
{
    stereo_width = std::max(0.0, std::min(1.0, width));
    // Calculate microphone angles based on stereo width
    // Width 0.0 = both mics at center (mono)
    // Width 1.0 = mics opposite each other (180 degree spread)
    // Default 0.7 = 126 degrees: the L/R modulation phase differs by
    // ~126 degrees of rotation, which is what makes the image travel
    // around instead of pulsing in place. (The old 60-degree cap gave
    // a ~35-55 degree phase difference -- a flat, tremolo-like image.)
    double angle_spread = M_PI * stereo_width;
    // Symmetric around mic_angle reference
    mic_angle_left = mic_angle + angle_spread / 2.0;
    mic_angle_right = mic_angle - angle_spread / 2.0;
}

void leslie_simulator::set_fixed_speeds(double horn_rpm, double drum_rpm)
{
    target_horn_speed.store(horn_rpm * 2.0 * M_PI / 60.0);
    target_drum_speed.store(drum_rpm * 2.0 * M_PI / 60.0);
}

void leslie_simulator::stop()
{
    target_horn_speed.store(0.0);
    target_drum_speed.store(0.0);
}

double leslie_simulator::calculate_distance(
    double angle, double radius, double mic_dist, double mic_ang) const
{
    double dx = radius * std::cos(angle) - mic_dist * std::cos(mic_ang);
    double dy = radius * std::sin(angle) - mic_dist * std::sin(mic_ang);
    return std::sqrt(dx * dx + dy * dy);
}

double leslie_simulator::apply_tone_filter(double input, double angle, double mic_ang, biquad_filter &filter)
{
    double direction = std::cos(angle - mic_ang);
    double brightness = 0.5 * (1.0 + direction);
    double cutoff_hz = min_horn_cutoff + brightness * (max_horn_cutoff - min_horn_cutoff);
    cutoff_hz = std::max(200.0, std::min(cutoff_hz, sample_rate * 0.45));

    filter.set_lowpass(cutoff_hz, sample_rate);
    return filter.process(input);
}

void leslie_simulator::process(const double *input, double *output_left, double *output_right, size_t n_samples)
{
    double time_step = 1.0 / sample_rate;

    // Snapshot the targets once per block: they are set from the MIDI thread.
    const double target_horn = target_horn_speed.load();
    const double target_drum = target_drum_speed.load();

    for (size_t i = 0; i < n_samples; i++)
    {
        // Update speeds towards targets (physics-based acceleration/deceleration)
        double delta_horn = target_horn - current_horn_speed;
        if (delta_horn != 0.0)
        {
            double rate = (delta_horn > 0.0) ? (1.0 / accel_time) : (1.0 / decel_time);
            current_horn_speed += delta_horn * rate * time_step;
            // Clamp to prevent overshoot
            if ((delta_horn > 0.0 && current_horn_speed > target_horn) ||
                (delta_horn < 0.0 && current_horn_speed < target_horn))
            {
                current_horn_speed = target_horn;
            }
        }

        double delta_drum = target_drum - current_drum_speed;
        if (delta_drum != 0.0)
        {
            double rate = (delta_drum > 0.0) ? (1.0 / accel_time) : (1.0 / decel_time);
            current_drum_speed += delta_drum * rate * time_step;
            // Clamp to prevent overshoot
            if ((delta_drum > 0.0 && current_drum_speed > target_drum) ||
                (delta_drum < 0.0 && current_drum_speed < target_drum))
            {
                current_drum_speed = target_drum;
            }
        }

        // Update rotation angles with current speeds
        current_horn_angle += current_horn_speed * time_step;
        current_drum_angle += current_drum_speed * time_step;

        // Wrap angles to [0, 2π)
        current_horn_angle = std::fmod(current_horn_angle, 2.0 * M_PI);
        if (current_horn_angle < 0)
            current_horn_angle += 2.0 * M_PI;

        current_drum_angle = std::fmod(current_drum_angle, 2.0 * M_PI);
        if (current_drum_angle < 0)
            current_drum_angle += 2.0 * M_PI;

        // Apply crossover filtering
        double horn_input = horn_highpass.process(input[i]);
        double drum_input = drum_lowpass.process(input[i]);

        // Write to delay lines (shared for both channels)
        horn_delay->write(horn_input);
        drum_delay->write(drum_input);

        // Calculate source-to-mic distances separately for each microphone
        double horn_dist_left = calculate_distance(current_horn_angle, horn_radius, mic_distance, mic_angle_left);
        double horn_dist_right = calculate_distance(current_horn_angle, horn_radius, mic_distance, mic_angle_right);
        double drum_dist_left = calculate_distance(current_drum_angle, drum_radius, mic_distance, mic_angle_left);
        double drum_dist_right = calculate_distance(current_drum_angle, drum_radius, mic_distance, mic_angle_right);

        double horn_delay_left = horn_dist_left / SPEED_OF_SOUND * sample_rate;
        double horn_delay_right = horn_dist_right / SPEED_OF_SOUND * sample_rate;
        double drum_delay_left = drum_dist_left / SPEED_OF_SOUND * sample_rate;
        double drum_delay_right = drum_dist_right / SPEED_OF_SOUND * sample_rate;

        // Read delayed signals with interpolation for each channel, adding the
        // cabinet early reflections (multiple Doppler-shifted paths -> chorus).
        double horn_out_left = horn_delay->read_at(horn_delay_left) +
                               reflection_output(*horn_delay, current_horn_angle, horn_radius, mic_angle_left);
        double horn_out_right = horn_delay->read_at(horn_delay_right) +
                                reflection_output(*horn_delay, current_horn_angle, horn_radius, mic_angle_right);
        double drum_out_left = drum_delay->read_at(drum_delay_left) +
                               reflection_output(*drum_delay, current_drum_angle, drum_radius, mic_angle_left);
        double drum_out_right = drum_delay->read_at(drum_delay_right) +
                                reflection_output(*drum_delay, current_drum_angle, drum_radius, mic_angle_right);

        // Apply tone filter (per-channel biquad, each with its own mic angle)
        horn_out_left = apply_tone_filter(horn_out_left, current_horn_angle, mic_angle_left, horn_tone_l);
        horn_out_right = apply_tone_filter(horn_out_right, current_horn_angle, mic_angle_right, horn_tone_r);

        // Amplitude modulation from spherical spreading (pressure ∝ 1/d), derived
        // from the same source-to-mic distance that sets the delay. The horn is
        // near-omnidirectional thanks to its diffuser, so it only gets a mild
        // directivity term on top; the drum is treated as omnidirectional and so
        // varies purely with 1/d.
        double horn_amp_left = (mic_distance / horn_dist_left) *
                               (0.70 + 0.30 * std::cos(current_horn_angle - mic_angle_left));
        double horn_amp_right = (mic_distance / horn_dist_right) *
                                (0.70 + 0.30 * std::cos(current_horn_angle - mic_angle_right));
        double drum_amp_left = mic_distance / drum_dist_left;
        double drum_amp_right = mic_distance / drum_dist_right;

        horn_out_left *= horn_amp_left;
        horn_out_right *= horn_amp_right;
        drum_out_left *= drum_amp_left;
        drum_out_right *= drum_amp_right;

        // Mix outputs with stereo width
        // As stereo width increases, horn contribution becomes more distinct between channels
        double width_factor = 0.3 + 0.4 * stereo_width; // 0.3 to 0.7 range
        double horn_mix = width_factor;
        double drum_mix = 1.0 - width_factor * 0.3; // Drum stays more centered

        // Normalize to maintain ~0.9x total gain (matching original behavior)
        double normalizer = 0.9 / (horn_mix + drum_mix);

        output_left[i] = (horn_out_left * horn_mix + drum_out_left * drum_mix) * normalizer;
        output_right[i] = (horn_out_right * horn_mix + drum_out_right * drum_mix) * normalizer;
    }
}
