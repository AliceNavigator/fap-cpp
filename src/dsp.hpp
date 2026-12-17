#pragma once

#include <vector>

#include "common.hpp"

namespace fap {

// ---- ITU-R BS.1770-4 loudness (pyloudnorm compatible) --------------------

struct Biquad {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
};

Biquad design_high_shelf(double gain_db, double q, double fc, double rate);
Biquad design_high_pass(double q, double fc, double rate);

// scipy.signal.lfilter(b, a, x) behaviour: direct form II transposed, zero
// initial state.
void biquad_filter(const Biquad& f, double* x, size_t n);

// `data` is interleaved float64 in [-1, 1]; returns integrated loudness (LUFS).
double integrated_loudness(const std::vector<double>& data, int channels, int rate,
                           double block_size);

// Same measurement on de-interleaved channels.  Identical arithmetic, but each
// block sum walks contiguous memory instead of a strided interleaved buffer.
double integrated_loudness(const std::vector<std::vector<double>>& channels, int rate,
                           double block_size);

struct LimitInfo {
    bool limited = false;
    double first_second = 0.0;
    double last_second = 0.0;
};

// Loudness normalisation with `peak` (dBFS) as a ceiling on the output peak.
std::vector<double> loudness_normalize(std::vector<double> data, int channels, int rate,
                                       double peak, double loudness, double block_size,
                                       bool hard_clip, LimitInfo& info);

}  // namespace fap
