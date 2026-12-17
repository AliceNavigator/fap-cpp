#include "pitch.hpp"

#include <algorithm>
#include <atomic>
#if defined(__AVX2__)
#include <immintrin.h>
#elif defined(__SSE2__)
#include <emmintrin.h>
#endif
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdlib>
#include <exception>
#include <limits>
#include <mutex>
#include <thread>
#include <vector>

#include "common.hpp"

namespace fap {
namespace {

using Complex = std::complex<double>;

struct Candidate {
    double frequency = 0.0;
    double strength = 0.0;
};

constexpr double kOctaveCost = 0.01;
constexpr double kOctaveJumpCost = 0.35;
constexpr double kVoicedUnvoicedCost = 0.14;
constexpr double kSilenceThreshold = 0.03;
constexpr double kInterpolationDepth = 0.5;  // AC_HANNING

// ---------------------------------------------------------------------------
// FFT: mixed-radix decimation-in-time transform, plus a real-input wrapper.
// ---------------------------------------------------------------------------

#if defined(__AVX2__)
// 2 packed complex doubles per vector.
static inline __m256d cmul2(__m256d x, __m256d y) {
    const __m256d y_re = _mm256_permute_pd(y, 0x0);
    const __m256d y_im = _mm256_permute_pd(y, 0xF);
    const __m256d x_sw = _mm256_permute_pd(x, 0x5);
    const __m256d t = _mm256_mul_pd(x_sw, y_im);
    const __m256d p1 = _mm256_fmsub_pd(x, y_re, t);
    const __m256d p2 = _mm256_fmadd_pd(x, y_re, t);
    return _mm256_blend_pd(p1, p2, 0xA);
}
#endif

struct FftPlan {
    int n = 0;
    std::vector<int> radices;           // applied in order, product == n
    std::vector<int> perm;              // dst[i] = src[perm[i]]
    mutable std::vector<char> visited;
    std::vector<Complex> roots;         // exp(-2*pi*i*k/n), k = 0..n/2
    std::vector<Complex> tw;            // per stage, radix-1 rows of half
    std::vector<int> stage_off;
    std::vector<int> stage_len;
    std::vector<int> stage_radix;

    static void factorize(int value, std::vector<int>& out) {
        out.clear();
        while (value % 4 == 0) {
            out.push_back(4);
            value /= 4;
        }
        if (value % 2 == 0) {
            out.push_back(2);
            value /= 2;
        }
        if (value % 3 == 0) {
            out.push_back(3);
            value /= 3;
        }
        while (value % 2 == 0) {
            out.push_back(2);
            value /= 2;
        }
    }

    Complex root_at(long long k) const {
        k %= n;
        if (k < 0) k += n;
        if (k <= n / 2) return roots[static_cast<size_t>(k)];
        return std::conj(roots[static_cast<size_t>(n - k)]);
    }

    static int digit_reverse(int i, const std::vector<int>& radices) {
        int out = 0;
        int rem = i;
        for (int r : radices) {
            out = out * r + rem % r;
            rem /= r;
        }
        return out;
    }

    void init(int size) {
        n = size;
        factorize(n, radices);
        perm.resize(static_cast<size_t>(n));
        visited.assign(static_cast<size_t>(n), 0);
        for (int i = 0; i < n; ++i) {
            perm[static_cast<size_t>(i)] = digit_reverse(i, radices);
        }
        roots.resize(static_cast<size_t>(n / 2 + 1));
        for (int k = 0; k <= n / 2; ++k) {
            const double angle = -2.0 * kPi * static_cast<double>(k) /
                                 static_cast<double>(n);
            roots[static_cast<size_t>(k)] = Complex(std::cos(angle), std::sin(angle));
        }

        stage_off.clear();
        stage_len.clear();
        stage_radix.clear();
        size_t total = 0;
        int len = 1;
        for (int r : radices) {
            len *= r;
            stage_off.push_back(static_cast<int>(total));
            stage_len.push_back(len);
            stage_radix.push_back(r);
            total += static_cast<size_t>(len / r) * static_cast<size_t>(r - 1);
        }
        tw.resize(total);
        size_t off = 0;
        int len2 = 1;
        for (int r : radices) {
            len2 *= r;
            const int half = len2 / r;
            const int step = n / len2;
            for (int k = 1; k < r; ++k) {
                for (int j = 0; j < half; ++j) {
                    tw[off + static_cast<size_t>(k - 1) * static_cast<size_t>(half) +
                       static_cast<size_t>(j)] =
                        root_at(static_cast<long long>(j) * k * step);
                }
            }
            off += static_cast<size_t>(half) * static_cast<size_t>(r - 1);
        }
    }

    void permute(std::vector<Complex>& a) const {
        std::fill(visited.begin(), visited.end(), 0);
        for (int i = 0; i < n; ++i) {
            if (visited[static_cast<size_t>(i)]) continue;
            const int first = perm[static_cast<size_t>(i)];
            if (first == i) {
                visited[static_cast<size_t>(i)] = 1;
                continue;
            }
            const Complex saved = a[static_cast<size_t>(i)];
            int j = i;
            for (;;) {
                visited[static_cast<size_t>(j)] = 1;
                const int k = perm[static_cast<size_t>(j)];
                if (k == i) {
                    a[static_cast<size_t>(j)] = saved;
                    break;
                }
                a[static_cast<size_t>(j)] = a[static_cast<size_t>(k)];
                j = k;
            }
        }
    }

    void stages(std::vector<Complex>& a) const {
        Complex* x = a.data();
        for (size_t s = 0; s < radices.size(); ++s) {
            const int r = stage_radix[s];
            const int len = stage_len[s];
            const int half = len / r;
            const Complex* tws = tw.data() + stage_off[s];
            for (int i = 0; i < n; i += len) {
                Complex* base = x + i;
                if (r == 4) {
                    const Complex* w1 = tws;
                    const Complex* w2 = tws + half;
                    const Complex* w3 = tws + 2 * half;
                    int j = 0;
#if defined(__AVX2__)
                    for (; j + 2 <= half; j += 2) {
                        const __m256d a0 = _mm256_loadu_pd(reinterpret_cast<double*>(base + j));
                        const __m256d b0 = cmul2(
                            _mm256_loadu_pd(reinterpret_cast<double*>(base + j + half)),
                            _mm256_loadu_pd(reinterpret_cast<const double*>(w1 + j)));
                        const __m256d c0 = cmul2(
                            _mm256_loadu_pd(reinterpret_cast<double*>(base + j + 2 * half)),
                            _mm256_loadu_pd(reinterpret_cast<const double*>(w2 + j)));
                        const __m256d d0 = cmul2(
                            _mm256_loadu_pd(reinterpret_cast<double*>(base + j + 3 * half)),
                            _mm256_loadu_pd(reinterpret_cast<const double*>(w3 + j)));
                        const __m256d t0 = _mm256_add_pd(a0, c0);
                        const __m256d t1 = _mm256_sub_pd(a0, c0);
                        const __m256d t2 = _mm256_add_pd(b0, d0);
                        const __m256d t3 = _mm256_sub_pd(b0, d0);
                        // rot = -i * t3
                        const __m256d sign = _mm256_castsi256_pd(_mm256_set_epi64x(
                            static_cast<long long>(0x8000000000000000ULL), 0,
                            static_cast<long long>(0x8000000000000000ULL), 0));
                        const __m256d rot =
                            _mm256_xor_pd(_mm256_permute_pd(t3, 0x5), sign);
                        _mm256_storeu_pd(reinterpret_cast<double*>(base + j),
                                         _mm256_add_pd(t0, t2));
                        _mm256_storeu_pd(reinterpret_cast<double*>(base + j + 2 * half),
                                         _mm256_sub_pd(t0, t2));
                        _mm256_storeu_pd(reinterpret_cast<double*>(base + j + half),
                                         _mm256_add_pd(t1, rot));
                        _mm256_storeu_pd(reinterpret_cast<double*>(base + j + 3 * half),
                                         _mm256_sub_pd(t1, rot));
                    }
#endif
                    for (; j < half; ++j) {
                        const Complex a0 = base[j];
                        const Complex b0 = base[j + half] * w1[j];
                        const Complex c0 = base[j + 2 * half] * w2[j];
                        const Complex d0 = base[j + 3 * half] * w3[j];
                        const Complex t0 = a0 + c0;
                        const Complex t1 = a0 - c0;
                        const Complex t2 = b0 + d0;
                        const Complex t3 = b0 - d0;
                        base[j] = t0 + t2;
                        base[j + 2 * half] = t0 - t2;
                        base[j + half] = t1 + Complex(t3.imag(), -t3.real());
                        base[j + 3 * half] = t1 + Complex(-t3.imag(), t3.real());
                    }
                } else if (r == 2) {
                    int j = 0;
#if defined(__AVX2__)
                    for (; j + 2 <= half; j += 2) {
                        const __m256d u = _mm256_loadu_pd(reinterpret_cast<double*>(base + j));
                        const __m256d h = _mm256_loadu_pd(
                            reinterpret_cast<double*>(base + j + half));
                        const __m256d v = cmul2(
                            h, _mm256_loadu_pd(reinterpret_cast<const double*>(tws + j)));
                        _mm256_storeu_pd(reinterpret_cast<double*>(base + j),
                                         _mm256_add_pd(u, v));
                        _mm256_storeu_pd(reinterpret_cast<double*>(base + j + half),
                                         _mm256_sub_pd(u, v));
                    }
#endif
                    for (; j < half; ++j) {
                        const Complex u = base[j];
                        const Complex v = base[j + half] * tws[j];
                        base[j] = u + v;
                        base[j + half] = u - v;
                    }
                } else {
                    const Complex* w1 = tws;
                    const Complex* w2 = tws + half;
                    const double k = 0.8660254037844386;
                    int j = 0;
#if defined(__AVX2__)
                    const __m256d vk = _mm256_set1_pd(k);
                    const __m256d vhalf = _mm256_set1_pd(0.5);
                    const __m256d vsign = _mm256_castsi256_pd(_mm256_set_epi64x(
                        static_cast<long long>(0x8000000000000000ULL), 0,
                        static_cast<long long>(0x8000000000000000ULL), 0));
                    for (; j + 2 <= half; j += 2) {
                        const __m256d a0 =
                            _mm256_loadu_pd(reinterpret_cast<double*>(base + j));
                        const __m256d b0 = cmul2(
                            _mm256_loadu_pd(reinterpret_cast<double*>(base + j + half)),
                            _mm256_loadu_pd(reinterpret_cast<const double*>(w1 + j)));
                        const __m256d c0 = cmul2(
                            _mm256_loadu_pd(
                                reinterpret_cast<double*>(base + j + 2 * half)),
                            _mm256_loadu_pd(reinterpret_cast<const double*>(w2 + j)));
                        const __m256d t0 = _mm256_add_pd(b0, c0);
                        const __m256d t1 = _mm256_sub_pd(b0, c0);
                        // rot = (t1.im, -t1.re) * sqrt(3)/2
                        const __m256d rot = _mm256_mul_pd(
                            _mm256_xor_pd(_mm256_permute_pd(t1, 0x5), vsign), vk);
                        const __m256d mid =
                            _mm256_sub_pd(a0, _mm256_mul_pd(t0, vhalf));
                        _mm256_storeu_pd(reinterpret_cast<double*>(base + j),
                                         _mm256_add_pd(a0, t0));
                        _mm256_storeu_pd(
                            reinterpret_cast<double*>(base + j + half),
                            _mm256_add_pd(mid, rot));
                        _mm256_storeu_pd(
                            reinterpret_cast<double*>(base + j + 2 * half),
                            _mm256_sub_pd(mid, rot));
                    }
#endif
                    for (; j < half; ++j) {
                        const Complex a0 = base[j];
                        const Complex b0 = base[j + half] * w1[j];
                        const Complex c0 = base[j + 2 * half] * w2[j];
                        const Complex t0 = b0 + c0;
                        const Complex t1 = b0 - c0;
                        // rot = -i * (sqrt(3)/2) * t1
                        const Complex rot(t1.imag() * k, -t1.real() * k);
                        base[j] = a0 + t0;
                        base[j + half] = a0 - 0.5 * t0 + rot;
                        base[j + 2 * half] = a0 - 0.5 * t0 - rot;
                    }
                }
            }
        }
    }

    void forward(std::vector<Complex>& a) const {
        permute(a);
        stages(a);
    }

    void transform(std::vector<Complex>& a, bool inverse) const {
        if (!inverse) {
            forward(a);
            return;
        }
        for (Complex& v : a) v = std::conj(v);
        forward(a);
        const double scale = 1.0 / static_cast<double>(n);
        for (Complex& v : a) v = std::conj(v) * scale;
    }
};

struct RealFft {
    int n = 0;
    int m = 0;
    FftPlan half;
    std::vector<Complex> roots;  // exp(-2*pi*i*k/n), k = 0..m

    void init(int size) {
        n = size;
        m = n / 2;
        half.init(m);
        roots.resize(static_cast<size_t>(m + 1));
        for (int k = 0; k <= m; ++k) {
            const double angle = -2.0 * kPi * static_cast<double>(k) /
                                 static_cast<double>(n);
            roots[static_cast<size_t>(k)] = Complex(std::cos(angle), std::sin(angle));
        }
    }

    // x[0..n-1] real -> out[0..m] complex (non-negative frequencies).
    void forward(const double* x, Complex* out, std::vector<Complex>& z) const {
        const int* perm = half.perm.data();
        for (int j = 0; j < m; ++j) {
            const int p = perm[j];
            z[static_cast<size_t>(j)] = Complex(x[2 * p], x[2 * p + 1]);
        }
        half.stages(z);
        const Complex z0 = z[0];
        const auto emit = [&](int k, const Complex& zk, const Complex& zmk) {
            const Complex even = 0.5 * (zk + zmk);
            const Complex diff = zk - zmk;
            // odd = diff / (2i)
            const Complex odd(0.5 * diff.imag(), -0.5 * diff.real());
            out[static_cast<size_t>(k)] =
                even + roots[static_cast<size_t>(k)] * odd;
        };
        emit(0, z0, std::conj(z0));
        for (int k = 1; k < m; ++k) {
            emit(k, z[static_cast<size_t>(k)],
                 std::conj(z[static_cast<size_t>(m - k)]));
        }
        emit(m, z0, std::conj(z0));
    }
};

struct Workspace {
    std::vector<Complex> z;
    std::vector<Complex> spectrum;
    std::vector<Complex> spectrum2;
    std::vector<double> power;
    std::vector<double> full;
    std::vector<double> time;
    std::vector<double> r;
    std::vector<long long> imax;
    std::vector<size_t> todo;

    Workspace(const RealFft& fft, int brent_ixmax, int max_candidates)
        : z(static_cast<size_t>(fft.m)),
          spectrum(static_cast<size_t>(fft.m + 1)),
          spectrum2(static_cast<size_t>(fft.m + 1)),
          power(static_cast<size_t>(fft.m + 1)),
          full(static_cast<size_t>(fft.n)),
          time(static_cast<size_t>(fft.n)),
          r(static_cast<size_t>(brent_ixmax) + 1),
          imax(static_cast<size_t>(max_candidates)) {}
};

// Praat NUM_interpolate_sinc: Hann-windowed sinc on the symmetric
// r[-limit..limit] array.  Deliberately not the ideal sinc function: the
// windowed kernel is what Praat computes, and the result has to match it.
double interpolate_sinc(const std::vector<double>& y, int limit, double x, int depth) {
    const long long virtual_n = 2LL * limit + 1;
    const double xp = x + static_cast<double>(limit) + 1.0;  // 1-based position
    const long long midleft = static_cast<long long>(std::floor(xp));
    const long long midright = midleft + 1;
    const auto value_at = [&](long long ix) -> double {
        long long lag = ix - static_cast<long long>(limit) - 1;
        if (lag < 0) lag = -lag;
        if (lag > limit) return 0.0;
        return y[static_cast<size_t>(lag)];
    };
    if (xp < 1.0) return value_at(1);
    if (xp > static_cast<double>(virtual_n)) return value_at(virtual_n);
    if (xp == static_cast<double>(midleft)) return value_at(midleft);
    long long max_depth = depth;
    max_depth = std::min(max_depth, midright - 1);
    max_depth = std::min(max_depth, virtual_n - midleft);
    if (max_depth < 3) {
        return value_at(static_cast<long long>(std::floor(xp + 0.5)));
    }
    const long long left = midright - max_depth;
    const long long right = midleft + max_depth;
    // Inside the loop the taps always stay inside the symmetric r[-limit..limit]
    // array: left >= 1 and right <= virtual_n because max_depth was clamped to
    // midright - 1 and virtual_n - midleft.  value_at() therefore reduces to
    // addressing r[|ix - limit - 1|] directly, so the two bounds checks are
    // hoisted out of the inner loop.
    const double* const ay = y.data();
    const long long lag_l0 = midleft - static_cast<long long>(limit) - 1;
    const long long lag_r0 = midright - static_cast<long long>(limit) - 1;
#if defined(__SSE2__)
    const double a0 = kPi * (xp - static_cast<double>(midleft));
    const double a1 = kPi * (static_cast<double>(midright) - xp);
    const double aa0 = a0 / (xp - static_cast<double>(left) + 1.0);
    const double daa0 = kPi / (xp - static_cast<double>(left) + 1.0);
    const double aa1 = a1 / (static_cast<double>(right) - xp + 1.0);
    const double daa1 = kPi / (static_cast<double>(right) - xp + 1.0);

    __m128d va = _mm_set_pd(a1, a0);
    __m128d vhalf = _mm_set_pd(0.5 * std::sin(a1), 0.5 * std::sin(a0));
    __m128d vcos = _mm_set_pd(std::cos(aa1), std::cos(aa0));
    __m128d vsin = _mm_set_pd(std::sin(aa1), std::sin(aa0));
    __m128d vcosd = _mm_set_pd(std::cos(daa1), std::cos(daa0));
    __m128d vsind = _mm_set_pd(std::sin(daa1), std::sin(daa0));
    __m128d acc = _mm_setzero_pd();
    const __m128d vpi = _mm_set1_pd(kPi);
    const __m128d vone = _mm_set1_pd(1.0);
    const __m128d vzero = _mm_setzero_pd();
    for (long long k = 0; k < max_depth; ++k) {
        long long lag_l = lag_l0 - k;
        long long lag_r = lag_r0 + k;
        lag_l = lag_l < 0 ? -lag_l : lag_l;
        lag_r = lag_r < 0 ? -lag_r : lag_r;
        const __m128d vv = _mm_set_pd(ay[lag_r], ay[lag_l]);
        const __m128d d = _mm_mul_pd(_mm_div_pd(vhalf, va), _mm_add_pd(vone, vcos));
        acc = _mm_add_pd(acc, _mm_mul_pd(vv, d));
        va = _mm_add_pd(va, vpi);
        const __m128d help = _mm_sub_pd(_mm_mul_pd(vcos, vcosd), _mm_mul_pd(vsin, vsind));
        vsin = _mm_add_pd(_mm_mul_pd(vcos, vsind), _mm_mul_pd(vsin, vcosd));
        vcos = help;
        vhalf = _mm_sub_pd(vzero, vhalf);
    }
    double lanes[2];
    _mm_storeu_pd(lanes, acc);
    return lanes[0] + lanes[1];
#else
    double result = 0.0;
    double a = kPi * (xp - static_cast<double>(midleft));
    double halfsina = 0.5 * std::sin(a);
    double aa = a / (xp - static_cast<double>(left) + 1.0);
    double daa = kPi / (xp - static_cast<double>(left) + 1.0);
    double cosaa = std::cos(aa), sinaa = std::sin(aa);
    const double cosdaa = std::cos(daa), sindaa = std::sin(daa);
    for (long long k = 0; k < max_depth; ++k) {
        const long long lag = lag_l0 - k;
        const double d = halfsina / a * (1.0 + cosaa);
        result += ay[lag < 0 ? -lag : lag] * d;
        a += kPi;
        const double help = cosaa * cosdaa - sinaa * sindaa;
        sinaa = cosaa * sindaa + sinaa * cosdaa;
        cosaa = help;
        halfsina = -halfsina;
    }
    a = kPi * (static_cast<double>(midright) - xp);
    halfsina = 0.5 * std::sin(a);
    aa = a / (static_cast<double>(right) - xp + 1.0);
    daa = kPi / (static_cast<double>(right) - xp + 1.0);
    cosaa = std::cos(aa);
    sinaa = std::sin(aa);
    const double cosdaa2 = std::cos(daa), sindaa2 = std::sin(daa);
    for (long long k = 0; k < max_depth; ++k) {
        const long long lag = lag_r0 + k;
        const double d = halfsina / a * (1.0 + cosaa);
        result += ay[lag < 0 ? -lag : lag] * d;
        a += kPi;
        const double help = cosaa * cosdaa2 - sinaa * sindaa2;
        sinaa = cosaa * sindaa2 + sinaa * cosdaa2;
        cosaa = help;
        halfsina = -halfsina;
    }
    return result;
#endif
}

double improve_maximum(const std::vector<double>& y, int limit, long long imax, int depth,
                       double* xout) {
    double a = static_cast<double>(imax - 1);
    double b = static_cast<double>(imax + 1);
    const double phi = 0.6180339887498949;
    double x1 = b - phi * (b - a);
    double x2 = a + phi * (b - a);
    double f1 = interpolate_sinc(y, limit, x1, depth);
    double f2 = interpolate_sinc(y, limit, x2, depth);
    for (int iteration = 0; iteration < 20; ++iteration) {
        if (f1 > f2) {
            b = x2;
            x2 = x1;
            f2 = f1;
            x1 = b - phi * (b - a);
            f1 = interpolate_sinc(y, limit, x1, depth);
        } else {
            a = x1;
            x1 = x2;
            f1 = f2;
            x2 = a + phi * (b - a);
            f2 = interpolate_sinc(y, limit, x2, depth);
        }
    }
    if (f1 > f2) {
        *xout = x1;
        return f1;
    }
    *xout = x2;
    return f2;
}

// ---------------------------------------------------------------------------
// Two-candidate refinement.  The golden-section searches are independent, and
// each step of each search needs exactly one sinc evaluation, so two searches
// can share one AVX2 register: four lanes = (search A left tail, A right tail,
// search B left tail, B right tail).  Every lane performs exactly the same
// operations in the same order as interpolate_sinc(), so the results are
// identical; only the trig recurrence latency is now hidden behind a second
// independent chain.
// ---------------------------------------------------------------------------

// True when both searches use depth exactly (so the fused kernel can assume a
// common, constant loop trip count for the whole search).
inline bool sinc2_applicable(long long imax, int depth) {
    // midleft stays within imax-1 .. imax+1 during the search, and
    // max_depth = min(depth, midright-1, virtual_n-midleft).  With
    // imax >= depth+2 both clamps are inactive for the whole search.
    return imax >= static_cast<long long>(depth) + 2;
}

#if defined(__AVX2__)
// Evaluate the windowed-sinc interpolation at xa and xb.  Preconditions:
// both imax values satisfy sinc2_applicable(depth).
void interpolate_sinc2(const double* ay, int limit, double xa, double xb, int depth,
                       double* fa, double* fb) {
    const long long virtual_n = 2LL * limit + 1;
    const long long lim = limit;
    const __m256d vpi = _mm256_set1_pd(kPi);
    const __m256d vone = _mm256_set1_pd(1.0);
    const __m256d vzero = _mm256_setzero_pd();

    const double xs[2] = {xa, xb};
    double a0[2], a1[2], aa0[2], daa0[2], aa1[2], daa1[2];
    long long lag_l0[2], lag_r0[2];
    for (int c = 0; c < 2; ++c) {
        const double xp = xs[c] + static_cast<double>(lim) + 1.0;
        const long long midleft = static_cast<long long>(std::floor(xp));
        const long long midright = midleft + 1;
        const long long left = midright - depth;
        const long long right = midleft + depth;
        a0[c] = kPi * (xp - static_cast<double>(midleft));
        a1[c] = kPi * (static_cast<double>(midright) - xp);
        aa0[c] = a0[c] / (xp - static_cast<double>(left) + 1.0);
        daa0[c] = kPi / (xp - static_cast<double>(left) + 1.0);
        aa1[c] = a1[c] / (static_cast<double>(right) - xp + 1.0);
        daa1[c] = kPi / (static_cast<double>(right) - xp + 1.0);
        lag_l0[c] = midleft - lim - 1;
        lag_r0[c] = midright - lim - 1;
    }
    (void)virtual_n;

    __m256d va = _mm256_set_pd(a1[1], a0[1], a1[0], a0[0]);
    __m256d vhalf = _mm256_set_pd(0.5 * std::sin(a1[1]), 0.5 * std::sin(a0[1]),
                                  0.5 * std::sin(a1[0]), 0.5 * std::sin(a0[0]));
    __m256d vcos = _mm256_set_pd(std::cos(aa1[1]), std::cos(aa0[1]), std::cos(aa1[0]),
                                 std::cos(aa0[0]));
    __m256d vsin = _mm256_set_pd(std::sin(aa1[1]), std::sin(aa0[1]), std::sin(aa1[0]),
                                 std::sin(aa0[0]));
    __m256d vcosd = _mm256_set_pd(std::cos(daa1[1]), std::cos(daa0[1]),
                                  std::cos(daa1[0]), std::cos(daa0[0]));
    __m256d vsind = _mm256_set_pd(std::sin(daa1[1]), std::sin(daa0[1]),
                                  std::sin(daa1[0]), std::sin(daa0[0]));
    __m256d acc = _mm256_setzero_pd();
    for (long long k = 0; k < depth; ++k) {
        long long ll[4] = {lag_l0[0] - k, lag_r0[0] + k, lag_l0[1] - k, lag_r0[1] + k};
        for (int c = 0; c < 4; ++c) ll[c] = ll[c] < 0 ? -ll[c] : ll[c];
        const __m256d vv = _mm256_set_pd(ay[ll[3]], ay[ll[2]], ay[ll[1]], ay[ll[0]]);
        const __m256d d = _mm256_mul_pd(_mm256_div_pd(vhalf, va), _mm256_add_pd(vone, vcos));
        acc = _mm256_add_pd(acc, _mm256_mul_pd(vv, d));
        va = _mm256_add_pd(va, vpi);
        const __m256d help = _mm256_sub_pd(_mm256_mul_pd(vcos, vcosd),
                                           _mm256_mul_pd(vsin, vsind));
        vsin = _mm256_add_pd(_mm256_mul_pd(vcos, vsind), _mm256_mul_pd(vsin, vcosd));
        vcos = help;
        vhalf = _mm256_sub_pd(vzero, vhalf);
    }
    double lanes[4];
    _mm256_storeu_pd(lanes, acc);
    *fa = lanes[0] + lanes[1];
    *fb = lanes[2] + lanes[3];
}

// Two independent golden-section searches, advanced in lockstep.
void improve_maximum2(const std::vector<double>& y, int limit, long long imax_a,
                      long long imax_b, int depth, double* xout_a, double* yout_a,
                      double* xout_b, double* yout_b) {
    const double phi = 0.6180339887498949;
    double a[2], b[2], x1[2], x2[2], f1[2], f2[2];
    const long long im[2] = {imax_a, imax_b};
    for (int c = 0; c < 2; ++c) {
        a[c] = static_cast<double>(im[c] - 1);
        b[c] = static_cast<double>(im[c] + 1);
        x1[c] = b[c] - phi * (b[c] - a[c]);
        x2[c] = a[c] + phi * (b[c] - a[c]);
    }
    const double* ay = y.data();
    const int lim = limit;
    interpolate_sinc2(ay, lim, x1[0], x1[1], depth, &f1[0], &f1[1]);
    interpolate_sinc2(ay, lim, x2[0], x2[1], depth, &f2[0], &f2[1]);
    for (int iteration = 0; iteration < 20; ++iteration) {
        double probe[2];
        bool probe_is_first[2];
        for (int c = 0; c < 2; ++c) {
            if (f1[c] > f2[c]) {
                b[c] = x2[c];
                x2[c] = x1[c];
                f2[c] = f1[c];
                x1[c] = b[c] - phi * (b[c] - a[c]);
                probe[c] = x1[c];
                probe_is_first[c] = true;
            } else {
                a[c] = x1[c];
                x1[c] = x2[c];
                f1[c] = f2[c];
                x2[c] = a[c] + phi * (b[c] - a[c]);
                probe[c] = x2[c];
                probe_is_first[c] = false;
            }
        }
        double r0 = 0.0, r1 = 0.0;
        interpolate_sinc2(ay, lim, probe[0], probe[1], depth, &r0, &r1);
        if (probe_is_first[0]) f1[0] = r0; else f2[0] = r0;
        if (probe_is_first[1]) f1[1] = r1; else f2[1] = r1;
    }
    if (f1[0] > f2[0]) { *xout_a = x1[0]; *yout_a = f1[0]; }
    else { *xout_a = x2[0]; *yout_a = f2[0]; }
    if (f1[1] > f2[1]) { *xout_b = x1[1]; *yout_b = f1[1]; }
    else { *xout_b = x2[1]; *yout_b = f2[1]; }
}
#endif

inline bool frequency_is_voiced(double frequency, double ceiling) {
    // Praat: f > 0.0 && f < ceiling (strict).
    return frequency > 0.0 && frequency < ceiling;
}

struct Frame {
    double intensity = 0.0;
    std::vector<Candidate> candidates;  // candidates[0] is always voiceless
};

std::vector<double> pitch_track_impl(const std::vector<const std::vector<float>*>& channels,
                                     int rate, double pitch_floor, double pitch_ceiling,
                                     double voicing_threshold, int threads,
                                     std::vector<double>* strengths) {
    std::vector<double> result;
    if (strengths) strengths->clear();
    if (rate <= 0 || channels.empty() || pitch_floor <= 0 ||
        pitch_ceiling <= pitch_floor) {
        return result;
    }

    size_t n = channels.front()->size();
    for (const auto* channel : channels) n = std::min(n, channel->size());
    if (n == 0) return result;

    // Praat clips the ceiling to the Nyquist frequency.
    pitch_ceiling = std::min(pitch_ceiling, 0.5 * static_cast<double>(rate));
    if (pitch_ceiling <= pitch_floor) return result;

    const double dx = 1.0 / static_cast<double>(rate);
    const double duration = static_cast<double>(n) * dx;
    const double dt = 0.75 / pitch_floor;      // periodsPerWindow / floor / 4
    const double dt_window = 3.0 / pitch_floor;

    long long nsamp_window = static_cast<long long>(std::floor(dt_window / dx));
    const long long halfnsamp_window = nsamp_window / 2 - 1;
    if (halfnsamp_window < 2) return result;
    nsamp_window = halfnsamp_window * 2;

    const long long nsamp_period = static_cast<long long>(std::floor(1.0 / dx / pitch_floor));
    const long long halfnsamp_period = nsamp_period / 2 + 1;
    const long long maximum_lag = std::min(
        static_cast<long long>(std::floor(static_cast<double>(nsamp_window) / 3.0)) + 2,
        nsamp_window);

    if (dt_window > duration) return result;
    const long long frames =
        static_cast<long long>(std::floor((duration - dt_window) / dt)) + 1;
    if (frames < 1) return result;
    const double mid_time = -0.5 * dx + 0.5 * duration;  // Sound starts at 0
    const double t1 = mid_time - 0.5 * static_cast<double>(frames) * dt + 0.5 * dt;

    // Transform length: the smallest 2^a * 3^b that still gives a clean linear
    // autocorrelation for every lag the analysis touches (n >= 1.5 * window).
    // Allowing a single factor of three removes a quarter of the work at the
    // usual sample rates (8192 -> 6144 at 44.1/48 kHz) while the transform
    // stays exact to within rounding, which does not move any note.
    size_t nsamp_fft = 0;
    {
        const double need = nsamp_window * (1.0 + kInterpolationDepth);
        size_t best = 0;
        for (int three = 0; three <= 1; ++three) {
            size_t len = three ? 3u : 1u;
            for (int a = 1; a <= 24; ++a, len *= 2) {
                if (static_cast<double>(len) >= need) {
                    if (best == 0 || len < best) best = len;
                    break;
                }
            }
        }
        nsamp_fft = best;
    }
    const long long brent_ixmax =
        static_cast<long long>(std::floor(static_cast<double>(nsamp_window) * kInterpolationDepth));
    // Praat's maxnCandidates is max(requested, ceiling/floor): 40 for 1600/40.
    const int max_candidates = std::max(
        15, static_cast<int>(std::floor(pitch_ceiling / pitch_floor)));

    RealFft fft;
    fft.init(static_cast<int>(nsamp_fft));

    // Hanning window (Praat uses (N + 1) in the denominator).
    std::vector<double> window(static_cast<size_t>(nsamp_window) + 1, 0.0);
    for (long long i = 1; i <= nsamp_window; ++i) {
        window[static_cast<size_t>(i)] =
            0.5 - 0.5 * std::cos(static_cast<double>(i) * 2 * kPi /
                                 (static_cast<double>(nsamp_window) + 1.0));
    }

    // Normalized autocorrelation of the window, via the same real FFT path.
    std::vector<double> window_r(static_cast<size_t>(brent_ixmax) + 1, 0.0);
    {
        Workspace ws(fft, static_cast<int>(brent_ixmax), max_candidates);
        std::fill(ws.time.begin(), ws.time.end(), 0.0);
        for (long long i = 1; i <= nsamp_window; ++i) {
            ws.time[static_cast<size_t>(i - 1)] = window[static_cast<size_t>(i)];
        }
        fft.forward(ws.time.data(), ws.spectrum.data(), ws.z);
        for (int k = 0; k <= fft.m; ++k) {
            ws.power[static_cast<size_t>(k)] = std::norm(ws.spectrum[static_cast<size_t>(k)]);
        }
        for (int k = 0; k <= fft.m; ++k) {
            ws.full[static_cast<size_t>(k)] = ws.power[static_cast<size_t>(k)];
        }
        for (int k = 1; k < fft.m; ++k) {
            ws.full[static_cast<size_t>(fft.n - k)] = ws.power[static_cast<size_t>(k)];
        }
        fft.forward(ws.full.data(), ws.spectrum2.data(), ws.z);
        const double zero_lag = ws.spectrum2[0].real() / static_cast<double>(fft.n);
        window_r[0] = 1.0;
        if (std::fabs(zero_lag) > 1e-30) {
            for (long long i = 1; i <= brent_ixmax; ++i) {
                window_r[static_cast<size_t>(i)] =
                    (ws.spectrum2[static_cast<size_t>(i)].real() /
                     static_cast<double>(fft.n)) / zero_lag;
            }
        }
    }

    // Global peak of the mean-subtracted sound (Praat: per channel).
    double global_peak = 0.0;
    for (const auto* channel : channels) {
        double mean = 0.0;
        for (size_t i = 0; i < n; ++i) mean += (*channel)[i];
        mean /= static_cast<double>(n);
        for (size_t i = 0; i < n; ++i) {
            global_peak = std::max(
                global_peak, std::fabs(static_cast<double>((*channel)[i]) - mean));
        }
    }
    if (global_peak == 0.0) {
        result.assign(static_cast<size_t>(frames), 0.0);
        if (strengths) strengths->assign(static_cast<size_t>(frames), 0.0);
        return result;
    }

    std::vector<Frame> frames_data(static_cast<size_t>(frames));
    for (Frame& frame : frames_data) frame.candidates.reserve(static_cast<size_t>(max_candidates));

    const long long peak_start_unclipped = halfnsamp_window + 1 - halfnsamp_period;
    const long long peak_end_unclipped = halfnsamp_window + halfnsamp_period;
    const long long peak_start = std::max<long long>(1, peak_start_unclipped);
    const long long peak_end = std::min<long long>(nsamp_window, peak_end_unclipped);

    auto process_frame = [&](long long iframe, Workspace& ws) {
        Frame& frame = frames_data[static_cast<size_t>(iframe)];
        frame.intensity = 0.0;
        frame.candidates.clear();
        frame.candidates.push_back({0.0, 0.0});  // voiceless is always present

        const double t = t1 + static_cast<double>(iframe) * dt;
        const long long left_sample = static_cast<long long>(std::floor(t / dx)) + 1;
        const long long right_sample = left_sample + 1;

        std::fill(ws.full.begin(), ws.full.begin() + (fft.m + 1), 0.0);
        double local_peak = 0.0;
        bool valid = true;
        int channel_index = 0;
        for (const auto* channel : channels) {
            long long mean_start = right_sample - nsamp_period;
            long long mean_end = left_sample + nsamp_period;
            mean_start = std::max<long long>(1, mean_start);
            mean_end = std::min<long long>(static_cast<long long>(n), mean_end);
            if (mean_end < mean_start) {
                valid = false;
                break;
            }
            double local_mean = 0.0;
            for (long long i = mean_start; i <= mean_end; ++i) {
                local_mean += (*channel)[static_cast<size_t>(i - 1)];
            }
            local_mean /= static_cast<double>(mean_end - mean_start + 1);

            const long long start_sample = right_sample - halfnsamp_window;
            const long long end_sample = left_sample + halfnsamp_window;
            if (start_sample < 1 || end_sample > static_cast<long long>(n)) {
                valid = false;
                break;
            }

            // Window the analysis block, then zero only the padding: the first
            // nsamp_window entries are overwritten anyway, so filling the whole
            // buffer first would touch them twice.
            {
                const float* src = channel->data() + (start_sample - 1);
                const double* w = window.data() + 1;
                double* dst = ws.time.data();
                long long j = 0;
#if defined(__AVX2__)
                const __m256d vmean = _mm256_set1_pd(local_mean);
                for (; j + 4 <= nsamp_window; j += 4) {
                    const __m128 vf =
                        _mm_loadu_ps(src + j);
                    const __m256d vs = _mm256_cvtps_pd(vf);
                    const __m256d vw = _mm256_loadu_pd(w + j);
                    _mm256_storeu_pd(dst + j, _mm256_mul_pd(_mm256_sub_pd(vs, vmean), vw));
                }
#endif
                for (; j < nsamp_window; ++j) {
                    const double sample = static_cast<double>(src[j]);
                    dst[j] = (sample - local_mean) * w[j];
                }
                std::fill(dst + nsamp_window, ws.time.data() + ws.time.size(), 0.0);
            }
            // Peak over the analysis window.  max_pd(v, acc) reproduces
            // std::max(acc, v) exactly: a NaN in v is ignored either way.
            {
                const long long first = peak_start - 1;
                const long long last = peak_end - 1;
                const double* p = ws.time.data();
                long long j = first;
#if defined(__AVX2__)
                __m256d vacc = _mm256_setzero_pd();
                const __m256d vabs = _mm256_castsi256_pd(_mm256_set1_epi64x(
                    static_cast<long long>(0x7FFFFFFFFFFFFFFFULL)));
                for (; j + 4 <= last + 1; j += 4) {
                    const __m256d v = _mm256_and_pd(_mm256_loadu_pd(p + j), vabs);
                    vacc = _mm256_max_pd(v, vacc);
                }
                double lanes[4];
                _mm256_storeu_pd(lanes, vacc);
                const double lane_max = std::max(
                    std::max(std::max(lanes[0], lanes[1]), std::max(lanes[2], lanes[3])),
                    local_peak);
                local_peak = lane_max;
#endif
                for (; j <= last; ++j) {
                    local_peak = std::max(local_peak, std::fabs(p[j]));
                }
            }

            fft.forward(ws.time.data(), ws.spectrum.data(), ws.z);
            // The 1/n of the inverse transform is folded into a single rounding
            // of the reciprocal, halving the divisions in the r[] loop below.
            const double* spec = reinterpret_cast<const double*>(ws.spectrum.data());
            double* pow = ws.full.data();
            const int nk = fft.m + 1;
            int k = 0;
            if (channel_index == 0) {
#if defined(__AVX2__)
                for (; k + 2 <= nk; k += 2) {
                    const __m256d v = _mm256_loadu_pd(spec + 2 * k);
                    const __m256d sq = _mm256_mul_pd(v, v);
                    // [re*re, im*im, re*re, im*im]
                    const __m256d swapped = _mm256_permute_pd(sq, 0x5);
                    const __m256d sum = _mm256_add_pd(sq, swapped);
                    // keep the two real lanes (0 and 2)
                    const __m128d lo = _mm256_castpd256_pd128(sum);
                    const __m128d hi = _mm256_extractf128_pd(sum, 1);
                    _mm_storeu_pd(pow + k, _mm_unpacklo_pd(lo, hi));
                }
#endif
                for (; k < nk; ++k) {
                    pow[k] = std::norm(ws.spectrum[static_cast<size_t>(k)]);
                }
            } else {
#if defined(__AVX2__)
                for (; k + 2 <= nk; k += 2) {
                    const __m256d v = _mm256_loadu_pd(spec + 2 * k);
                    const __m256d sq = _mm256_mul_pd(v, v);
                    const __m256d swapped = _mm256_permute_pd(sq, 0x5);
                    const __m256d sum = _mm256_add_pd(sq, swapped);
                    const __m128d lo = _mm256_castpd256_pd128(sum);
                    const __m128d hi = _mm256_extractf128_pd(sum, 1);
                    const __m128d cur = _mm_loadu_pd(pow + k);
                    _mm_storeu_pd(pow + k, _mm_add_pd(cur, _mm_unpacklo_pd(lo, hi)));
                }
#endif
                for (; k < nk; ++k) {
                    pow[k] += std::norm(ws.spectrum[static_cast<size_t>(k)]);
                }
            }
            ++channel_index;
        }
        if (!valid) return;

        // Praat clamps intensity to 1.0 (local peak can exceed the global peak
        // because the local mean differs from the global mean).
        frame.intensity = std::min(1.0, local_peak / global_peak);
        if (local_peak == 0.0) return;

        for (int k = 1; k < fft.m; ++k) {
            ws.full[static_cast<size_t>(fft.n - k)] = ws.full[static_cast<size_t>(k)];
        }
        fft.forward(ws.full.data(), ws.spectrum2.data(), ws.z);
        const double zero_lag = ws.spectrum2[0].real() / static_cast<double>(fft.n);
        if (std::fabs(zero_lag) <= 1e-30) return;

        ws.r[0] = 1.0;
        {
            const double* spec2 = reinterpret_cast<const double*>(ws.spectrum2.data());
            const double* wr = window_r.data();
            double* r = ws.r.data();
            const double inv_n = 1.0 / static_cast<double>(fft.n);
            long long i = 1;
#if defined(__AVX2__)
            const __m128d vinv = _mm_set1_pd(inv_n);
            const __m128d vzero_lag = _mm_set1_pd(zero_lag);
            for (; i + 2 <= brent_ixmax + 1; i += 2) {
                const __m256d v = _mm256_loadu_pd(spec2 + 2 * i);
                const __m128d lo = _mm256_castpd256_pd128(v);
                const __m128d hi = _mm256_extractf128_pd(v, 1);
                const __m128d re = _mm_unpacklo_pd(lo, hi);  // [re_i, re_i+1]
                const __m128d scaled = _mm_mul_pd(re, vinv);
                const __m128d den = _mm_mul_pd(vzero_lag, _mm_loadu_pd(wr + i));
                _mm_storeu_pd(r + i, _mm_div_pd(scaled, den));
            }
#endif
            for (; i <= brent_ixmax; ++i) {
                r[i] = (spec2[2 * i] * inv_n) / (zero_lag * wr[i]);
            }
        }

        // Candidate maxima (threshold is half the voicing threshold, exactly as
        // in Praat).
        std::fill(ws.imax.begin(), ws.imax.end(), 0);
        for (long long i = 2; i < maximum_lag && i < brent_ixmax; ++i) {
            const double previous = ws.r[static_cast<size_t>(i - 1)];
            const double current = ws.r[static_cast<size_t>(i)];
            const double next = ws.r[static_cast<size_t>(i + 1)];
            if (!(current > 0.5 * voicing_threshold)) continue;
            if (!(current > previous && current >= next)) continue;

            const double dr = 0.5 * (next - previous);
            const double d2r = 2.0 * current - previous - next;
            if (std::fabs(d2r) < 1e-12) continue;
            const double frequency = 1.0 / dx / (static_cast<double>(i) + dr / d2r);
            if (!(frequency > 0.0)) continue;

            double strength = interpolate_sinc(
                ws.r, static_cast<int>(brent_ixmax), 1.0 / dx / frequency, 30);
            if (strength > 1.0) strength = 1.0 / strength;

            int place = 0;
            if (static_cast<int>(frame.candidates.size()) < max_candidates) {
                frame.candidates.push_back({frequency, strength});
                place = static_cast<int>(frame.candidates.size()) - 1;
            } else {
                double weakest = 2.0;
                int weakest_place = 0;
                for (int iweak = 1; iweak < max_candidates; ++iweak) {
                    const double local_strength =
                        frame.candidates[static_cast<size_t>(iweak)].strength -
                        kOctaveCost * std::log2(
                            pitch_floor /
                            frame.candidates[static_cast<size_t>(iweak)].frequency);
                    if (local_strength < weakest) {
                        weakest = local_strength;
                        weakest_place = iweak;
                    }
                }
                if (strength - kOctaveCost * std::log2(pitch_floor / frequency) > weakest) {
                    place = weakest_place;
                }
            }
            if (place > 0) {
                frame.candidates[static_cast<size_t>(place)] = {frequency, strength};
                ws.imax[static_cast<size_t>(place)] = i;
            }
        }

        // Second pass: refine frequency and strength of each candidate.  Two
        // candidates with the same interpolation depth are refined together,
        // which halves the latency-bound trig recurrence (see
        // improve_maximum2); everything else takes the scalar path.
        const int limit_i = static_cast<int>(brent_ixmax);
        ws.todo.clear();
        for (size_t i = 1; i < frame.candidates.size(); ++i) {
            if (frame.candidates[i].frequency > 0.0) ws.todo.push_back(i);
        }
        const auto apply = [&](Candidate& candidate, double xmid, double ymid) {
            candidate.frequency = 1.0 / dx / xmid;
            if (ymid > 1.0) ymid = 1.0 / ymid;
            candidate.strength = ymid;
        };
        const auto depth_of = [&](const Candidate& c) {
            return c.frequency > 0.3 / dx ? 700 : 70;
        };
        for (size_t t = 0; t < ws.todo.size(); ++t) {
            const size_t ci = ws.todo[t];
            Candidate& candidate = frame.candidates[ci];
            const int depth = depth_of(candidate);
#if defined(__AVX2__)
            if (t + 1 < ws.todo.size()) {
                const size_t cj = ws.todo[t + 1];
                Candidate& other = frame.candidates[cj];
                if (depth_of(other) == depth &&
                    sinc2_applicable(ws.imax[ci], depth) &&
                    sinc2_applicable(ws.imax[cj], depth)) {
                    double xa = 0.0, ya = 0.0, xb = 0.0, yb = 0.0;
                    improve_maximum2(ws.r, limit_i, ws.imax[ci], ws.imax[cj], depth,
                                     &xa, &ya, &xb, &yb);
                    apply(candidate, xa, ya);
                    apply(other, xb, yb);
                    ++t;
                    continue;
                }
            }
#endif
            double xmid = 0.0;
            const double ymid =
                improve_maximum(ws.r, limit_i, ws.imax[ci], depth, &xmid);
            apply(candidate, xmid, ymid);
        }
    };

    if (threads <= 1 || frames <= 1) {
        Workspace ws(fft, static_cast<int>(brent_ixmax), max_candidates);
        for (long long iframe = 0; iframe < frames; ++iframe) {
            process_frame(iframe, ws);
        }
    } else {
        const int thread_count = std::min<int>(threads, static_cast<int>(frames));
        std::vector<Workspace> workspaces;
        workspaces.reserve(static_cast<size_t>(thread_count));
        for (int t = 0; t < thread_count; ++t) {
            workspaces.emplace_back(fft, static_cast<int>(brent_ixmax), max_candidates);
        }
        std::vector<std::thread> pool;
        pool.reserve(static_cast<size_t>(thread_count));
        std::exception_ptr first_error;
        std::mutex error_mutex;
        for (int t = 0; t < thread_count; ++t) {
            const long long first = frames * t / thread_count;
            const long long last = frames * (t + 1) / thread_count;
            pool.emplace_back([&, t, first, last]() {
                try {
                    Workspace& ws = workspaces[static_cast<size_t>(t)];
                    for (long long iframe = first; iframe < last; ++iframe) {
                        process_frame(iframe, ws);
                    }
                } catch (...) {
                    std::lock_guard<std::mutex> lock(error_mutex);
                    if (!first_error) first_error = std::current_exception();
                }
            });
        }
        for (auto& thread : pool) thread.join();
        if (first_error) std::rethrow_exception(first_error);
    }

    // Pitch_pathFinder.
    const double time_step_correction = 0.01 / dt;
    const double octave_jump_cost = kOctaveJumpCost * time_step_correction;
    const double voiced_unvoiced_cost = kVoicedUnvoicedCost * time_step_correction;
    const double ceiling = pitch_ceiling;

    std::vector<std::vector<double>> delta(static_cast<size_t>(frames));
    std::vector<std::vector<int>> psi(static_cast<size_t>(frames));

    for (long long iframe = 0; iframe < frames; ++iframe) {
        Frame& frame = frames_data[static_cast<size_t>(iframe)];
        delta[static_cast<size_t>(iframe)].resize(frame.candidates.size());
        psi[static_cast<size_t>(iframe)].assign(frame.candidates.size(), 0);

        double unvoiced_strength = 0.0;
        if (kSilenceThreshold > 0.0) {
            unvoiced_strength =
                2.0 - frame.intensity / (kSilenceThreshold / (1.0 + voicing_threshold));
        }
        unvoiced_strength = voicing_threshold + std::max(0.0, unvoiced_strength);

        for (size_t icand = 0; icand < frame.candidates.size(); ++icand) {
            const Candidate& candidate = frame.candidates[icand];
            const bool voiceless = !frequency_is_voiced(candidate.frequency, ceiling);
            delta[static_cast<size_t>(iframe)][icand] =
                voiceless ? unvoiced_strength
                          : candidate.strength -
                                kOctaveCost * std::log2(ceiling / candidate.frequency);
        }
    }

    for (long long iframe = 1; iframe < frames; ++iframe) {
        Frame& previous_frame = frames_data[static_cast<size_t>(iframe - 1)];
        Frame& current_frame = frames_data[static_cast<size_t>(iframe)];
        const auto& previous_delta = delta[static_cast<size_t>(iframe - 1)];
        auto& current_delta = delta[static_cast<size_t>(iframe)];
        auto& current_psi = psi[static_cast<size_t>(iframe)];

        for (size_t icand2 = 0; icand2 < current_frame.candidates.size(); ++icand2) {
            const double f2 = current_frame.candidates[icand2].frequency;
            double maximum = -1e30;
            int place = 0;
            for (size_t icand1 = 0; icand1 < previous_frame.candidates.size(); ++icand1) {
                const double f1 = previous_frame.candidates[icand1].frequency;
                const bool previous_voiceless = !frequency_is_voiced(f1, ceiling);
                const bool current_voiceless = !frequency_is_voiced(f2, ceiling);
                double transition_cost = 0.0;
                if (current_voiceless) {
                    if (!previous_voiceless) transition_cost = voiced_unvoiced_cost;
                } else {
                    if (previous_voiceless) {
                        transition_cost = voiced_unvoiced_cost;
                    } else {
                        transition_cost = octave_jump_cost * std::fabs(std::log2(f1 / f2));
                    }
                }
                const double value =
                    previous_delta[icand1] - transition_cost + current_delta[icand2];
                if (value > maximum) {
                    maximum = value;
                    place = static_cast<int>(icand1);
                }
            }
            current_delta[icand2] = maximum;
            current_psi[icand2] = place;
        }
    }

    size_t place = 0;
    if (frames > 0) {
        const auto& last_delta = delta[static_cast<size_t>(frames - 1)];
        double maximum = last_delta[0];
        for (size_t icand = 1; icand < last_delta.size(); ++icand) {
            if (last_delta[icand] > maximum) {
                maximum = last_delta[icand];
                place = icand;
            }
        }
    }

    result.assign(static_cast<size_t>(frames), 0.0);
    if (strengths) strengths->assign(static_cast<size_t>(frames), 0.0);
    for (long long iframe = frames - 1; iframe >= 0; --iframe) {
        const Candidate& winner =
            frames_data[static_cast<size_t>(iframe)].candidates[place];
        if (frequency_is_voiced(winner.frequency, ceiling)) {
            result[static_cast<size_t>(iframe)] = winner.frequency;
            if (strengths) {
                (*strengths)[static_cast<size_t>(iframe)] = winner.strength;
            }
        }
        place = static_cast<size_t>(psi[static_cast<size_t>(iframe)][place]);
    }

    return result;
}

}  // namespace

std::vector<double> pitch_track(const std::vector<float>& audio, int rate,
                                double pitch_floor, double pitch_ceiling,
                                double voicing_threshold, int threads,
                                std::vector<double>* strengths) {
    std::vector<const std::vector<float>*> channels{&audio};
    return pitch_track_impl(channels, rate, pitch_floor, pitch_ceiling,
                            voicing_threshold, threads, strengths);
}

std::vector<double> pitch_track(const std::vector<std::vector<float>>& channels, int rate,
                                double pitch_floor, double pitch_ceiling,
                                double voicing_threshold, int threads,
                                std::vector<double>* strengths) {
    std::vector<const std::vector<float>*> refs;
    refs.reserve(channels.size());
    for (const auto& channel : channels) refs.push_back(&channel);
    return pitch_track_impl(refs, rate, pitch_floor, pitch_ceiling,
                            voicing_threshold, threads, strengths);
}

std::string note_from_midi(int midi) {
    static const char* names[12] = {"C",  "C\xE2\x99\xAF", "D", "D\xE2\x99\xAF", "E",
                                    "F",  "F\xE2\x99\xAF", "G", "G\xE2\x99\xAF", "A",
                                    "A\xE2\x99\xAF", "B"};
    int index = midi % 12;
    if (index < 0) index += 12;
    const int octave = midi / 12 - 1;
    return std::string(names[index]) + std::to_string(octave);
}

std::string hz_to_note(double hz) {
    if (!(hz > 0.0) || std::isnan(hz) || std::isinf(hz)) return "";
    const double midi = 12.0 * (std::log2(hz) - std::log2(440.0)) + 69.0;
    return note_from_midi(static_cast<int>(py_round(midi)));
}

}  // namespace fap
