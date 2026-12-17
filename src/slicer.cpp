#include "slicer.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <utility>

namespace fap {
namespace {

long long reflect_index(long long i, long long n) {
    if (n <= 1) return 0;
    const long long period = 2 * n - 2;
    i %= period;
    if (i < 0) i += period;
    return i < n ? i : period - i;
}

// argmin over the half open range [begin, end): returns a 0 based index
// *relative to the range*.  Negative bounds count from the end.
template <typename T>
long long argmin_range(const std::vector<T>& values, long long begin, long long end) {
    const long long n = static_cast<long long>(values.size());
    if (begin < 0) begin = std::max<long long>(n + begin, 0);
    if (end < 0) end = std::max<long long>(n + end, 0);
    if (begin > n) begin = n;
    if (end > n) end = n;
    if (begin >= end) return 0;
    long long best = begin;
    for (long long i = begin + 1; i < end; ++i) {
        if (values[i] < values[best]) best = i;
    }
    return best - begin;
}

std::vector<std::vector<float>> concat_chunks(const std::vector<std::vector<float>>& chunks) {
    size_t total = 0;
    for (const auto& c : chunks) total += c.size();
    std::vector<float> merged;
    merged.reserve(total);
    for (const auto& c : chunks) merged.insert(merged.end(), c.begin(), c.end());
    return {std::move(merged)};
}

std::vector<std::vector<float>> merge_short_chunks(
    const std::vector<std::vector<float>>& chunks, double max_duration, int rate) {
    std::vector<std::vector<float>> merged;
    std::vector<std::vector<float>> buffer;
    long long length = 0;

    for (const auto& chunk : chunks) {
        if (length + static_cast<long long>(chunk.size()) > max_duration * rate &&
            !buffer.empty()) {
            std::vector<float> joined = concat_chunks(buffer).front();
            merged.push_back(std::move(joined));
            buffer.clear();
            buffer.push_back(chunk);
            // Deliberately reset to 0 rather than set to the new chunk length:
            // the reference implementation does the same, and the resulting
            // chunk boundaries are part of the expected output.
            length = 0;
        } else {
            buffer.push_back(chunk);
            length += static_cast<long long>(chunk.size());
        }
    }

    if (!buffer.empty()) merged.push_back(concat_chunks(buffer).front());
    return merged;
}

std::vector<std::vector<float>> slice_by_max_duration(const std::vector<float>& audio,
                                                      double max_duration, int rate) {
    std::vector<std::vector<float>> out;
    if (!(max_duration > 0) || rate <= 0) {
        out.push_back(audio);
        return out;
    }
    if (static_cast<double>(audio.size()) > max_duration * rate) {
        const long long n = static_cast<long long>(audio.size());
        const long long n_chunks =
            static_cast<long long>(std::ceil(static_cast<double>(n) / (max_duration * rate)));
        if (n_chunks < 1) {
            out.push_back(audio);
            return out;
        }
        const long long chunk_size =
            static_cast<long long>(std::ceil(static_cast<double>(n) / n_chunks));
        if (chunk_size < 1) {
            out.push_back(audio);
            return out;
        }
        for (long long i = 0; i < n; i += chunk_size) {
            const long long end = std::min(n, i + chunk_size);
            out.emplace_back(audio.begin() + i, audio.begin() + end);
        }
    } else {
        out.push_back(audio);
    }
    return out;
}

class Slicer {
public:
    Slicer(int sr, double threshold, double min_length, double min_interval,
           double hop_size, double max_sil_kept)
        : sr_(sr) {
        if (!(min_length >= min_interval && min_interval >= hop_size)) {
            throw std::invalid_argument(
                "The following condition must be satisfied: min_length >= min_interval >= "
                "hop_size");
        }
        if (!(max_sil_kept >= hop_size)) {
            throw std::invalid_argument(
                "The following condition must be satisfied: max_sil_kept >= hop_size");
        }

        const double min_interval_samples = sr * min_interval / 1000.0;
        threshold_ = std::pow(10.0, threshold / 20.0);
        hop_size_ = static_cast<long long>(std::nearbyint(sr * hop_size / 1000.0));
        if (hop_size_ < 1) hop_size_ = 1;
        win_size_ = std::min(static_cast<long long>(std::nearbyint(min_interval_samples)),
                             4 * hop_size_);
        min_length_ = static_cast<long long>(
            std::nearbyint(sr * min_length / 1000.0 / static_cast<double>(hop_size_)));
        min_interval_ = static_cast<long long>(
            std::nearbyint(min_interval_samples / static_cast<double>(hop_size_)));
        max_sil_kept_ = static_cast<long long>(std::nearbyint(
            sr * max_sil_kept / 1000.0 / static_cast<double>(hop_size_)));
    }

    std::vector<std::vector<float>> slice(const std::vector<float>& waveform) const {
        if (static_cast<long long>(waveform.size()) <= min_length_) {
            return {waveform};
        }

        const std::vector<double> rms_list = numpy_rms(waveform, win_size_, hop_size_);
        if (rms_list.empty()) return {waveform};

        std::vector<std::pair<long long, long long>> sil_tags;
        long long silence_start = -1;
        long long clip_start = 0;
        const long long total_rms = static_cast<long long>(rms_list.size());

        for (long long i = 0; i < total_rms; ++i) {
            const double rms = rms_list[static_cast<size_t>(i)];
            if (rms < threshold_) {
                if (silence_start < 0) silence_start = i;
                continue;
            }
            if (silence_start < 0) continue;

            const bool is_leading_silence = silence_start == 0 && i > max_sil_kept_;
            const bool need_slice_middle =
                (i - silence_start >= min_interval_) && (i - clip_start >= min_length_);
            if (!is_leading_silence && !need_slice_middle) {
                silence_start = -1;
                continue;
            }

            if (i - silence_start <= max_sil_kept_) {
                const long long pos =
                    argmin_range(rms_list, silence_start, i + 1) + silence_start;
                if (silence_start == 0) {
                    sil_tags.emplace_back(0, pos);
                } else {
                    sil_tags.emplace_back(pos, pos);
                }
                clip_start = pos;
            } else if (i - silence_start <= max_sil_kept_ * 2) {
                long long pos = argmin_range(rms_list, i - max_sil_kept_,
                                             silence_start + max_sil_kept_ + 1);
                pos += i - max_sil_kept_;
                const long long pos_l = argmin_range(rms_list, silence_start,
                                                     silence_start + max_sil_kept_ + 1) +
                                        silence_start;
                const long long pos_r =
                    argmin_range(rms_list, i - max_sil_kept_, i + 1) + i - max_sil_kept_;

                if (silence_start == 0) {
                    sil_tags.emplace_back(0, pos_r);
                    clip_start = pos_r;
                } else {
                    sil_tags.emplace_back(std::min(pos_l, pos), std::max(pos_r, pos));
                    clip_start = std::max(pos_r, pos);
                }
            } else {
                const long long pos_l = argmin_range(rms_list, silence_start,
                                                     silence_start + max_sil_kept_ + 1) +
                                        silence_start;
                const long long pos_r =
                    argmin_range(rms_list, i - max_sil_kept_, i + 1) + i - max_sil_kept_;
                if (silence_start == 0) {
                    sil_tags.emplace_back(0, pos_r);
                } else {
                    sil_tags.emplace_back(pos_l, pos_r);
                }
                clip_start = pos_r;
            }
            silence_start = -1;
        }

        if (silence_start >= 0 && total_rms - silence_start >= min_interval_) {
            const long long silence_end = std::min(total_rms, silence_start + max_sil_kept_);
            const long long pos =
                argmin_range(rms_list, silence_start, silence_end + 1) + silence_start;
            sil_tags.emplace_back(pos, total_rms + 1);
        }

        if (sil_tags.empty()) return {waveform};


        std::vector<std::vector<float>> chunks;
        if (sil_tags.front().first > 0) {
            chunks.push_back(apply_slice(waveform, 0, sil_tags.front().first));
        }
        for (size_t i = 0; i + 1 < sil_tags.size(); ++i) {
            chunks.push_back(apply_slice(waveform, sil_tags[i].second,
                                         sil_tags[i + 1].first));
        }
        if (sil_tags.back().second < total_rms) {
            chunks.push_back(apply_slice(waveform, sil_tags.back().second, total_rms));
        }
        return chunks;
    }

private:
    std::vector<float> apply_slice(const std::vector<float>& waveform, long long begin,
                                   long long end) const {
        const long long n = static_cast<long long>(waveform.size());
        long long start = begin * hop_size_;
        long long stop = std::min<long long>(n, end * hop_size_);
        if (start < 0) start = 0;
        if (stop < start) stop = start;
        return std::vector<float>(waveform.begin() + start, waveform.begin() + stop);
    }

    static std::vector<double> numpy_rms(const std::vector<float>& y, long long frame_length,
                                         long long hop_length) {
        const long long pad = frame_length / 2;
        const long long n = static_cast<long long>(y.size());
        const long long total = n + 2 * pad;
        const long long n_frames = 1 + (total - frame_length) / hop_length;
        std::vector<double> rms;
        if (n_frames <= 0) return rms;
        rms.resize(static_cast<size_t>(n_frames));

        const float* const src = y.data();
        for (long long f = 0; f < n_frames; ++f) {
            const long long lo = f * hop_length;
            const long long hi = lo + frame_length;
            double sum = 0.0;
            long long k = lo;
            const long long head_end = std::min(hi, pad);
            for (; k < head_end; ++k) {
                const double v = y[static_cast<size_t>(reflect_index(k - pad, n))];
                sum += v * v;
            }
            const long long mid_end = std::min(hi, pad + n);
            if (k < mid_end) {
                const float* p = src + (k - pad);
                for (; k < mid_end; ++k) {
                    const double v = static_cast<double>(*p++);
                    sum += v * v;
                }
            }
            for (; k < hi; ++k) {
                const double v = y[static_cast<size_t>(reflect_index(k - pad, n))];
                sum += v * v;
            }
            rms[static_cast<size_t>(f)] = std::sqrt(sum / frame_length);
        }
        return rms;
    }

    int sr_;
    double threshold_ = 0.0;
    long long hop_size_ = 1;
    long long win_size_ = 1;
    long long min_length_ = 0;
    long long min_interval_ = 0;
    long long max_sil_kept_ = 0;
};

}  // namespace

std::vector<std::vector<float>> slice_audio_v2(const std::vector<float>& audio, int rate,
                                               const SliceOptions& options) {
    if (rate <= 0) return {audio};

    if (static_cast<double>(audio.size()) / rate < options.min_duration) {
        auto chunks = slice_by_max_duration(audio, options.max_duration, rate);
        if (options.merge_short) {
            chunks = merge_short_chunks(chunks, options.max_duration, rate);
        }
        return chunks;
    }

    Slicer slicer(rate, options.top_db, options.min_duration * 1000.0,
                  options.min_silence_duration * 1000.0, options.hop_length,
                  options.max_silence_kept * 1000.0);
    auto sliced = slicer.slice(audio);
    if (options.merge_short) {
        sliced = merge_short_chunks(sliced, options.max_duration, rate);
    }

    std::vector<std::vector<float>> out;
    for (const auto& chunk : sliced) {
        auto parts = slice_by_max_duration(chunk, options.max_duration, rate);
        for (auto& p : parts) out.push_back(std::move(p));
    }
    return out;
}

}  // namespace fap
