#include <cstddef>
#include <vector>

#include "../utils/circular_buffer.h"

struct filter
{
  inline virtual void process(double const *input,
                              double *output,
                              size_t n_samples) = 0;
};

class comb_filter final : public filter
{
  double gain;
  double damping;
  size_t buffer_size;
  circular_buffer<double> buffer;
  double lp_filter_1 = 0;

public:
  comb_filter(double gain, double damping, size_t buffer_size);

  void set_gain(double new_gain) { gain = new_gain; }
  void set_damping(double new_damping) { damping = new_damping; }
  virtual void process(double const *input,
                       double *output,
                       size_t n_samples) override;
};

class all_pass_filter final : public filter
{
  double gain;
  size_t buffer_size;
  circular_buffer<double> buffer;

public:
  all_pass_filter(double gain, size_t buffer_size);
  virtual void process(double const *input,
                       double *output,
                       size_t n_samples) override;
};

class reverb
{
  // Separate filter banks for left and right channels
  std::vector<comb_filter> comb_filters_left;
  std::vector<comb_filter> comb_filters_right;
  std::vector<all_pass_filter> all_pass_filters_left;
  std::vector<all_pass_filter> all_pass_filters_right;

  size_t buffer_size;
  double dry;
  double wet;
  double room;
  double damping;

  // Cross-mix coefficients for stereo width (hardcoded at 15%)
  static constexpr double cross_mix = 0.15;

  // Scratch buffers, preallocated so the audio thread never allocates.
  std::vector<double> temp_left;
  std::vector<double> temp_right;
  std::vector<double> cross_left;
  std::vector<double> cross_right;

public:
  reverb(double room, double damping, double dry, double wet, size_t buffer_size);

  // Update the coefficients baked in at construction (room = comb gain).
  void set_parameters(double room, double damping, double dry, double wet);

  // Planar stereo: input/output hold n_samples of L followed by n_samples of R.
  // The block size is explicit (it need not match the size passed to the ctor).
  void process(const double *input, double *output, size_t n_samples);
};