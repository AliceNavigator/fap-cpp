#include "dsp.hpp"

#include <limits>

#if defined(__SSE2__)
#include <xmmintrin.h>
#endif

namespace fap {
namespace {

// Flushes subnormals (FTZ + DAZ) while the analysis filters run; only the
// measurement copy is ever in scope.
class ScopedFlushDenormals {
public:
#if defined(__SSE2__)
    ScopedFlushDenormals() : saved_(_mm_getcsr()) {
        _mm_setcsr(saved_ | 0x8040u);  // FTZ (bit 15) | DAZ (bit 6)
    }
    ~ScopedFlushDenormals() { _mm_setcsr(saved_); }
    ScopedFlushDenormals(const ScopedFlushDenormals&) = delete;
    ScopedFlushDenormals& operator=(const ScopedFlushDenormals&) = delete;

private:
    unsigned int saved_;
#endif
};

}  // namespace

Biquad design_high_shelf(double gain_db, double q, double fc, double rate) {
    const double A = std::pow(10.0, gain_db / 40.0);
    const double w0 = 2.0 * kPi * (fc / rate);
    const double alpha = std::sin(w0) / (2.0 * q);
    const double cos_w0 = std::cos(w0);
    const double sqrt_A = std::sqrt(A);

    const double b0 = A * ((A + 1) + (A - 1) * cos_w0 + 2 * sqrt_A * alpha);
    const double b1 = -2 * A * ((A - 1) + (A + 1) * cos_w0);
    const double b2 = A * ((A + 1) + (A - 1) * cos_w0 - 2 * sqrt_A * alpha);
    const double a0 = (A + 1) - (A - 1) * cos_w0 + 2 * sqrt_A * alpha;
    const double a1 = 2 * ((A - 1) - (A + 1) * cos_w0);
    const double a2 = (A + 1) - (A - 1) * cos_w0 - 2 * sqrt_A * alpha;

    Biquad f;
    f.b0 = b0 / a0;
    f.b1 = b1 / a0;
    f.b2 = b2 / a0;
    f.a1 = a1 / a0;
    f.a2 = a2 / a0;
    return f;
}

Biquad design_high_pass(double q, double fc, double rate) {
    const double w0 = 2.0 * kPi * (fc / rate);
    const double alpha = std::sin(w0) / (2.0 * q);
    const double cos_w0 = std::cos(w0);

    const double b0 = (1 + cos_w0) / 2;
    const double b1 = -(1 + cos_w0);
    const double b2 = (1 + cos_w0) / 2;
    const double a0 = 1 + alpha;
    const double a1 = -2 * cos_w0;
    const double a2 = 1 - alpha;

    Biquad f;
    f.b0 = b0 / a0;
    f.b1 = b1 / a0;
    f.b2 = b2 / a0;
    f.a1 = a1 / a0;
    f.a2 = a2 / a0;
    return f;
}

void biquad_filter(const Biquad& f, double* x, size_t n) {
    double z1 = 0.0;
    double z2 = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double in = x[i];
        const double out = f.b0 * in + z1;
        z1 = f.b1 * in - f.a1 * out + z2;
        z2 = f.b2 * in - f.a2 * out;
        x[i] = out;
    }
}

namespace {

// Gating stage of BS.1770-4, shared by both entry points: identical order of
// operations, only the block sums above differ in memory layout.
double finish_loudness(const std::vector<std::vector<double>>& z, int ch_count,
                       const double* G, long long num_blocks) {
    std::vector<double> block_loudness(static_cast<size_t>(num_blocks), 0.0);
    for (long long j = 0; j < num_blocks; ++j) {
        double sum = 0.0;
        for (int ch = 0; ch < ch_count; ++ch) sum += G[ch] * z[ch][j];
        block_loudness[j] = -0.691 + 10.0 * std::log10(sum);
    }

    std::vector<long long> gated;
    for (long long j = 0; j < num_blocks; ++j) {
        if (block_loudness[j] >= -70.0) gated.push_back(j);
    }

    std::vector<double> z_avg(static_cast<size_t>(ch_count), 0.0);
    for (int ch = 0; ch < ch_count; ++ch) {
        double sum = 0.0;
        for (long long j : gated) sum += z[ch][j];
        z_avg[ch] = gated.empty() ? std::numeric_limits<double>::quiet_NaN()
                                  : sum / static_cast<double>(gated.size());
    }

    double sum_gz = 0.0;
    for (int ch = 0; ch < ch_count; ++ch) sum_gz += G[ch] * z_avg[ch];
    const double gamma_r = -0.691 + 10.0 * std::log10(sum_gz) - 10.0;

    gated.clear();
    for (long long j = 0; j < num_blocks; ++j) {
        if (block_loudness[j] > gamma_r && block_loudness[j] > -70.0) gated.push_back(j);
    }

    for (int ch = 0; ch < ch_count; ++ch) {
        double sum = 0.0;
        for (long long j : gated) sum += z[ch][j];
        double mean = gated.empty() ? std::numeric_limits<double>::quiet_NaN()
                                    : sum / static_cast<double>(gated.size());
        // No gated block at all: the mean is undefined, so treat it as 0.
        if (std::isnan(mean)) mean = 0.0;
        z_avg[ch] = mean;
    }

    sum_gz = 0.0;
    for (int ch = 0; ch < ch_count; ++ch) sum_gz += G[ch] * z_avg[ch];
    return -0.691 + 10.0 * std::log10(sum_gz);
}

}  // namespace

double integrated_loudness(const std::vector<double>& data, int channels, int rate,
                           double block_size) {
    const size_t num_samples = channels > 0 ? data.size() / channels : 0;
    const int ch_count = channels > 0 ? channels : 0;
    const double T = static_cast<double>(num_samples) / rate;
    const double T_g = block_size;
    const double step = 0.25;  // 75 % overlap

    const long long num_blocks = py_round((T - T_g) / (T_g * step)) + 1;
    if (num_blocks <= 0) {
        return -std::numeric_limits<double>::infinity();
    }

    const double G[5] = {1.0, 1.0, 1.0, 1.41, 1.41};

    std::vector<std::vector<double>> z(static_cast<size_t>(ch_count),
                                       std::vector<double>(static_cast<size_t>(num_blocks),
                                                           0.0));
    for (int ch = 0; ch < ch_count; ++ch) {
        for (long long j = 0; j < num_blocks; ++j) {
            const long long l = static_cast<long long>(T_g * (j * step) * rate);
            long long u = static_cast<long long>(T_g * (j * step + 1) * rate);
            if (u > static_cast<long long>(num_samples)) u = num_samples;
            if (l >= u) continue;
            double sum = 0.0;
            for (long long i = l; i < u; ++i) {
                const double v = data[static_cast<size_t>(i) * ch_count + ch];
                sum += v * v;
            }
            z[ch][j] = sum / (T_g * rate);
        }
    }
    return finish_loudness(z, ch_count, G, num_blocks);
}

double integrated_loudness(const std::vector<std::vector<double>>& channels, int rate,
                           double block_size) {
    const int ch_count = static_cast<int>(channels.size());
    const size_t num_samples = ch_count > 0 ? channels[0].size() : 0;
    const double T = static_cast<double>(num_samples) / rate;
    const double T_g = block_size;
    const double step = 0.25;  // 75 % overlap

    const long long num_blocks = py_round((T - T_g) / (T_g * step)) + 1;
    if (num_blocks <= 0) {
        return -std::numeric_limits<double>::infinity();
    }

    const double G[5] = {1.0, 1.0, 1.0, 1.41, 1.41};

    std::vector<std::vector<double>> z(static_cast<size_t>(ch_count),
                                       std::vector<double>(static_cast<size_t>(num_blocks),
                                                           0.0));
    // The block boundaries do not depend on the channel, so they are resolved
    // once; every block sum keeps the original ascending sample order.
    std::vector<long long> lo(static_cast<size_t>(num_blocks));
    std::vector<long long> hi(static_cast<size_t>(num_blocks));
    for (long long j = 0; j < num_blocks; ++j) {
        lo[static_cast<size_t>(j)] = static_cast<long long>(T_g * (j * step) * rate);
        long long u = static_cast<long long>(T_g * (j * step + 1) * rate);
        if (u > static_cast<long long>(num_samples)) u = num_samples;
        hi[static_cast<size_t>(j)] = u;
    }
    for (int ch = 0; ch < ch_count; ++ch) {
        const double* src = channels[static_cast<size_t>(ch)].data();
        double* out = z[static_cast<size_t>(ch)].data();
        for (long long j = 0; j < num_blocks; ++j) {
            const long long l = lo[static_cast<size_t>(j)];
            const long long u = hi[static_cast<size_t>(j)];
            if (l >= u) continue;
            double sum = 0.0;
            for (long long i = l; i < u; ++i) {
                const double v = src[i];
                sum += v * v;
            }
            out[j] = sum / (T_g * rate);
        }
    }
    return finish_loudness(z, ch_count, G, num_blocks);
}


namespace {

void mark_range(LimitInfo& info, size_t frame, int rate) {
    const double t = static_cast<double>(frame) / static_cast<double>(rate);
    if (!info.limited) {
        info.limited = true;
        info.first_second = t;
        info.last_second = t;
    } else {
        if (t < info.first_second) info.first_second = t;
        if (t > info.last_second) info.last_second = t;
    }
}

// Same bookkeeping without the per-sample division.  Both callers walk the
// buffer in ascending frame order, so the first touched frame is the earliest
// and the last touched frame is the latest one.
struct LimitSpan {
    long long first = -1;
    long long last = -1;

    void touch(size_t frame) {
        if (first < 0) first = static_cast<long long>(frame);
        last = static_cast<long long>(frame);
    }

    void commit(LimitInfo& info, int rate) const {
        if (first < 0) return;
        info.limited = true;
        info.first_second = static_cast<double>(first) / static_cast<double>(rate);
        info.last_second = static_cast<double>(last) / static_cast<double>(rate);
    }
};

// Peak limiter after the Nyquist "Limiter" plug-in (Steve Daulton): sliding
// peak over 4 steps, evaluated one step ahead, with the per-step gains joined
// by linear interpolation instead of a zero-order hold.  One envelope is shared
// by all channels so the stereo image is preserved.
void smooth_limit(std::vector<double>& data, int channels, int rate, double ceiling,
                  LimitInfo& info) {
    const size_t frames = channels > 0 ? data.size() / channels : 0;
    if (frames == 0) return;
    const long long step =
        std::max<long long>(1, static_cast<long long>(std::llround(10.0 / 3000.0 * rate)));
    const long long n_step = static_cast<long long>(frames) / step + 1;
    std::vector<double> ctrl(static_cast<size_t>(n_step) + 2, 1.0);

    // The window of step j is [j*step - 3*step, j*step + step), i.e. exactly
    // four whole steps.  Taking the maximum of four per-step maxima therefore
    // gives the same value as scanning the window (max does not care about the
    // order, and starting from 0.0 drops NaNs either way), with a quarter of
    // the memory traffic.
    std::vector<double> block_max(static_cast<size_t>(n_step), 0.0);
    {
        const double* p = data.data();
        for (long long b = 0; b < n_step; ++b) {
            const long long lo = b * step;
            if (lo >= static_cast<long long>(frames)) break;
            const long long hi =
                std::min<long long>(static_cast<long long>(frames), lo + step);
            double e = 0.0;
            for (long long k = lo; k < hi; ++k) {
                const double* frame = p + static_cast<size_t>(k) * channels;
                for (int ch = 0; ch < channels; ++ch) e = std::max(e, std::fabs(frame[ch]));
            }
            block_max[static_cast<size_t>(b)] = e;
        }
    }
    for (long long j = 0; j < n_step; ++j) {
        const long long first = j - 3 > 0 ? j - 3 : 0;
        double e = 0.0;
        for (long long b = first; b <= j; ++b) e = std::max(e, block_max[static_cast<size_t>(b)]);
        ctrl[static_cast<size_t>(j)] = (e > ceiling) ? ceiling / e : 1.0;
    }
    ctrl[static_cast<size_t>(n_step)] = ctrl[static_cast<size_t>(n_step - 1)];

    const double* c = ctrl.data();
    LimitSpan span;
    for (long long j = 0; j < n_step; ++j) {
        // Both ends of the step are unity: the interpolated gain is exactly 1.0
        // for every sample in the block, so nothing to do.
        if (c[j] == 1.0 && c[j + 1] == 1.0) continue;
        const long long base = j * step;
        const long long limit = std::min<long long>(step, static_cast<long long>(frames) - base);
        const double c0 = c[j];
        const double dc = c[j + 1] - c[j];
        for (long long r = 0; r < limit; ++r) {
            const double frac = static_cast<double>(r) / static_cast<double>(step);
            const double g = c0 + dc * frac;
            if (g >= 1.0) continue;
            const size_t n = static_cast<size_t>(base + r);
            double* frame = data.data() + n * channels;
            for (int ch = 0; ch < channels; ++ch) frame[ch] *= g;
            span.touch(n);
        }
    }
    span.commit(info, rate);
}

}  // namespace

std::vector<double> loudness_normalize(std::vector<double> data, int channels, int rate,
                                       double peak, double loudness, double block_size,
                                       bool hard_clip, LimitInfo& info) {
    info = LimitInfo{};
    const size_t frames = channels > 0 ? data.size() / channels : 0;
    double current_peak = 0.0;
    for (double v : data) current_peak = std::max(current_peak, std::fabs(v));
    const double peak_gain = std::pow(10.0, peak / 20.0) / current_peak;

    const Biquad shelf = design_high_shelf(4.0, 1.0 / std::sqrt(2.0), 1500.0, rate);
    const Biquad hp = design_high_pass(0.5, 38.0, rate);
    // The meter filters a copy of the signal; the returned audio itself is only
    // scaled by the measured loudness gain (matching pyloudnorm).  The copy is
    // kept per channel, which lets the block sums walk contiguous memory, and it
    // is produced in the same pass that applies the peak gain.
    std::vector<std::vector<double>> meter_data(
        static_cast<size_t>(channels > 0 ? channels : 0));
    for (auto& channel : meter_data) channel.resize(frames);
    if (channels == 1) {
        double* dst = meter_data[0].data();
        for (size_t i = 0; i < frames; ++i) {
            const double v = data[i] * peak_gain;
            data[i] = v;
            dst[i] = v;
        }
    } else {
        for (size_t i = 0; i < frames; ++i) {
            double* frame = data.data() + i * static_cast<size_t>(channels);
            for (int ch = 0; ch < channels; ++ch) {
                const double v = frame[ch] * peak_gain;
                frame[ch] = v;
                meter_data[static_cast<size_t>(ch)][i] = v;
            }
        }
    }

    double measured = 0.0;
    {
        ScopedFlushDenormals flush;
        for (int ch = 0; ch < channels; ++ch) {
            std::vector<double>& channel = meter_data[static_cast<size_t>(ch)];
            biquad_filter(shelf, channel.data(), channel.size());
            biquad_filter(hp, channel.data(), channel.size());
        }
        measured = integrated_loudness(meter_data, rate, block_size);
    }
    meter_data.clear();
    meter_data.shrink_to_fit();

    const double ceiling = std::pow(10.0, peak / 20.0);
    const double gain = std::pow(10.0, (loudness - measured) / 20.0);
    for (double& v : data) v *= gain;

    if (hard_clip) {
        const size_t total = data.size();
        LimitSpan span;
        for (size_t i = 0; i < total; ++i) {
            double& v = data[i];
            bool hit = false;
            if (v > ceiling) {
                v = ceiling;
                hit = true;
            } else if (v < -ceiling) {
                v = -ceiling;
                hit = true;
            }
            if (hit) span.touch(channels > 0 ? i / channels : 0);
        }
        span.commit(info, rate);
    } else {
        smooth_limit(data, channels, rate, ceiling, info);
    }
    return data;
}

}  // namespace fap
