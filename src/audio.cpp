#include "audio.hpp"

#include <sndfile.h>

#include <cstring>

#if defined(__AVX2__)
#include <immintrin.h>
#endif

namespace fap {
namespace {

SNDFILE* open_read(const fs::path& file, SF_INFO& info) {
    std::memset(&info, 0, sizeof(info));
#if defined(_WIN32)
    return sf_wchar_open(file.c_str(), SFM_READ, &info);
#else
    return sf_open(file.c_str(), SFM_READ, &info);
#endif
}

SNDFILE* open_write(const fs::path& file, SF_INFO& info) {
#if defined(_WIN32)
    return sf_wchar_open(file.c_str(), SFM_WRITE, &info);
#else
    return sf_open(file.c_str(), SFM_WRITE, &info);
#endif
}

std::string lower_ascii_copy(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

// Format inferred from the file extension.
bool format_for_path(const fs::path& file, int& format, bool& lossy, std::string& error) {
    const std::string ext = lower_ascii_copy(suffix_of(file));
    lossy = false;
    if (ext == ".wav" || ext == ".wave") {
        format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
    } else if (ext == ".aiff" || ext == ".aif" || ext == ".aifc") {
        format = SF_FORMAT_AIFF | SF_FORMAT_PCM_16;
    } else if (ext == ".flac") {
        format = SF_FORMAT_FLAC | SF_FORMAT_PCM_16;
    } else if (ext == ".ogg" || ext == ".oga") {
        format = SF_FORMAT_OGG | SF_FORMAT_VORBIS;
        lossy = true;
    } else if (ext == ".mp3") {
        format = SF_FORMAT_MPEG | SF_FORMAT_MPEG_LAYER_III;
        lossy = true;
    } else {
        error = "Error opening '" + display_path(file) +
                "': File contains data in an unknown format.";
        return false;
    }
    return true;
}

}  // namespace

std::string sf_error_string() {
    const char* msg = sf_strerror(nullptr);
    return msg ? std::string(msg) : std::string("unknown error");
}

const std::set<std::string>& audio_extensions() {
    static const std::set<std::string> exts = {
        ".mp3", ".wav", ".flac", ".ogg", ".m4a", ".wma",
        ".aac", ".aiff", ".aif", ".aifc"};
    return exts;
}

std::string suffix_of(const fs::path& p) {
    std::string name = to_utf8(p.filename());
    auto pos = name.find_last_of('.');
    if (pos == std::string::npos || pos == 0 || pos + 1 == name.size()) return "";
    return name.substr(pos);
}

std::vector<FileEntry> list_audio_files(const fs::path& root,
                                        const std::set<std::string>& extensions,
                                        bool recursive) {
    std::vector<FileEntry> out;
    std::error_code ec;

    auto add = [&](const fs::path& p, bool is_file) {
        if (!is_file && !fap::is_regular_file(p)) return;
        if (!extensions.empty()) {
            if (extensions.find(suffix_of(p)) == extensions.end()) return;
        }
        FileEntry e;
        e.full = p;
        fs::path rel = p.lexically_relative(root);
        if (rel.empty()) rel = p.filename();
        e.rel = std::move(rel);
        out.push_back(std::move(e));
    };

    if (recursive) {
        fs::recursive_directory_iterator it(
            root, fs::directory_options::skip_permission_denied |
                      fs::directory_options::follow_directory_symlink,
            ec);
        fs::recursive_directory_iterator end;
        for (; !ec && it != end; it.increment(ec)) {
            std::error_code stat_ec;
            add(it->path(), it->is_regular_file(stat_ec));
        }
    } else {
        fs::directory_iterator it(root, ec);
        fs::directory_iterator end;
        for (; !ec && it != end; it.increment(ec)) {
            std::error_code stat_ec;
            add(it->path(), it->is_regular_file(stat_ec));
        }
    }

    // Case folded ordering: "A.wav" sorts next to "a.wav".
    std::vector<std::string> keys(out.size());
    std::vector<size_t> order(out.size());
    for (size_t i = 0; i < out.size(); ++i) {
        keys[i] = lower_ascii(to_utf8(out[i].rel));
        order[i] = i;
    }
    std::stable_sort(order.begin(), order.end(),
                     [&keys](size_t a, size_t b) { return keys[a] < keys[b]; });
    std::vector<FileEntry> sorted;
    sorted.reserve(out.size());
    for (size_t i : order) sorted.push_back(std::move(out[i]));
    return sorted;
}

bool audio_info(const fs::path& file, AudioInfo& info, std::string& error) {
    SF_INFO sf_info{};
    SNDFILE* sf = open_read(file, sf_info);
    if (!sf) {
        error = "Error opening '" + display_path(file) + "': " + sf_error_string();
        return false;
    }
    info.frames = static_cast<long long>(sf_info.frames);
    info.samplerate = sf_info.samplerate;
    info.channels = sf_info.channels;
    sf_close(sf);
    return true;
}

// Integer PCM is converted to [-1, 1] exactly like libsndfile's
// sf_readf_double/float: sample / 2^(bits-1).  Doing the conversion ourselves
// avoids last-bit differences between libsndfile builds (notably for FLAC).
static double pcm_to_double(long long value, int subtype) {
    switch (subtype) {
        case SF_FORMAT_PCM_U8:
        case SF_FORMAT_PCM_S8:
        case SF_FORMAT_PCM_16:
            return static_cast<double>(value) / 32768.0;
        case SF_FORMAT_PCM_24:
        case SF_FORMAT_PCM_32:
            return static_cast<double>(value) / 2147483648.0;
        default:
            return static_cast<double>(value);
    }
}

// Bulk PCM16 -> double/float conversion.  pcm_to_double() is a switch per
// sample; the subtype is constant for a whole file, so the scaling is hoisted
// and the loop vectorised.  Dividing by 2^15 is an exact power-of-two scaling,
// so the results are identical to the per-sample version.
#if defined(__AVX2__)
static void pcm16_to_double(const short* src, double* dst, size_t count) {
    const __m256d scale = _mm256_set1_pd(1.0 / 32768.0);
    size_t i = 0;
    for (; i + 8 <= count; i += 8) {
        const __m128i s = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i));
        const __m128i lo = _mm_cvtepi16_epi32(s);
        const __m128i hi = _mm_cvtepi16_epi32(_mm_srli_si128(s, 8));
        const __m256d d0 = _mm256_mul_pd(_mm256_cvtepi32_pd(lo), scale);
        const __m256d d1 = _mm256_mul_pd(_mm256_cvtepi32_pd(hi), scale);
        _mm256_storeu_pd(dst + i, d0);
        _mm256_storeu_pd(dst + i + 4, d1);
    }
    for (; i < count; ++i) dst[i] = static_cast<double>(src[i]) / 32768.0;
}

static void pcm16_to_float(const short* src, float* dst, size_t count) {
    const __m128 scale = _mm_set1_ps(1.0f / 32768.0f);
    size_t i = 0;
    for (; i + 8 <= count; i += 8) {
        const __m128i s = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i));
        const __m128i lo = _mm_cvtepi16_epi32(s);
        const __m128i hi = _mm_cvtepi16_epi32(_mm_srli_si128(s, 8));
        const __m128 f0 = _mm_mul_ps(_mm_cvtepi32_ps(lo), scale);
        const __m128 f1 = _mm_mul_ps(_mm_cvtepi32_ps(hi), scale);
        _mm_storeu_ps(dst + i, f0);
        _mm_storeu_ps(dst + i + 4, f1);
    }
    for (; i < count; ++i) dst[i] = static_cast<float>(static_cast<double>(src[i]) / 32768.0);
}
#endif

bool read_audio_double(const fs::path& file, std::vector<double>& interleaved,
                       int& channels, int& samplerate, std::string& error) {
    SF_INFO sf_info{};
    SNDFILE* sf = open_read(file, sf_info);
    if (!sf) {
        error = "Error opening '" + display_path(file) + "': " + sf_error_string();
        return false;
    }
    channels = sf_info.channels;
    samplerate = sf_info.samplerate;
    const sf_count_t frames = sf_info.frames;
    const int subtype = sf_info.format & SF_FORMAT_SUBMASK;
    const bool use_short = subtype == SF_FORMAT_PCM_16 || subtype == SF_FORMAT_PCM_U8 ||
                           subtype == SF_FORMAT_PCM_S8;
    const bool use_int = subtype == SF_FORMAT_PCM_24 || subtype == SF_FORMAT_PCM_32;

    if (use_short) {
        interleaved.resize(static_cast<size_t>(frames) * channels);
        const sf_count_t chunk_frames = 1 << 16;
        std::vector<short> buf(static_cast<size_t>(chunk_frames) * channels);
        sf_count_t done = 0;
        while (done < frames) {
            const sf_count_t want = std::min(chunk_frames, frames - done);
            const sf_count_t n = sf_readf_short(sf, buf.data(), want);
            if (n <= 0) break;
            double* dst = interleaved.data() + done * channels;
            const size_t count = static_cast<size_t>(n) * static_cast<size_t>(channels);
#if defined(__AVX2__)
            pcm16_to_double(buf.data(), dst, count);
#else
            for (size_t i = 0; i < count; ++i) {
                dst[i] = pcm_to_double(buf[i], subtype);
            }
#endif
            done += n;
        }
        sf_close(sf);
        if (done < 0) {
            error = "Error reading '" + display_path(file) + "'";
            return false;
        }
        interleaved.resize(static_cast<size_t>(done) * channels);
        return true;
    }
    if (use_int) {
        std::vector<int> buf(static_cast<size_t>(std::max<sf_count_t>(frames, 0)) * channels);
        sf_count_t got = frames > 0 ? sf_readf_int(sf, buf.data(), frames) : 0;
        sf_close(sf);
        if (got < 0) {
            error = "Error reading '" + display_path(file) + "'";
            return false;
        }
        interleaved.resize(static_cast<size_t>(got) * channels);
        for (size_t i = 0; i < interleaved.size(); ++i) {
            interleaved[i] = pcm_to_double(buf[i], subtype);
        }
        return true;
    }

    interleaved.assign(static_cast<size_t>(std::max<sf_count_t>(frames, 0)) * channels, 0.0);
    sf_count_t got = frames > 0 ? sf_readf_double(sf, interleaved.data(), frames) : 0;
    sf_close(sf);
    if (got < 0) {
        error = "Error reading '" + display_path(file) + "'";
        return false;
    }
    interleaved.resize(static_cast<size_t>(got) * channels);
    return true;
}

static bool read_audio_interleaved_float(const fs::path& file,
                                         std::vector<float>& interleaved,
                                         int& channels, int& samplerate,
                                         std::string& error) {
    SF_INFO sf_info{};
    SNDFILE* sf = open_read(file, sf_info);
    if (!sf) {
        error = "Error opening '" + display_path(file) + "': " + sf_error_string();
        return false;
    }
    samplerate = sf_info.samplerate;
    channels = sf_info.channels;
    const sf_count_t frames = sf_info.frames;
    const int subtype = sf_info.format & SF_FORMAT_SUBMASK;
    if (channels <= 0 || frames < 0) {
        sf_close(sf);
        error = "Error reading '" + display_path(file) + "'";
        return false;
    }

    const bool use_short = subtype == SF_FORMAT_PCM_16 || subtype == SF_FORMAT_PCM_U8 ||
                           subtype == SF_FORMAT_PCM_S8;
    sf_count_t got = 0;
    if (use_short) {
        interleaved.resize(static_cast<size_t>(frames) * channels);
        const sf_count_t chunk_frames = 1 << 16;
        std::vector<short> buf(static_cast<size_t>(chunk_frames) * channels);
        sf_count_t done = 0;
        while (done < frames) {
            const sf_count_t want = std::min(chunk_frames, frames - done);
            const sf_count_t n = sf_readf_short(sf, buf.data(), want);
            if (n <= 0) break;
            float* dst = interleaved.data() + done * channels;
            const size_t count = static_cast<size_t>(n) * static_cast<size_t>(channels);
#if defined(__AVX2__)
            pcm16_to_float(buf.data(), dst, count);
#else
            for (size_t i = 0; i < count; ++i) {
                dst[i] = static_cast<float>(pcm_to_double(buf[i], subtype));
            }
#endif
            done += n;
        }
        sf_close(sf);
        if (done < 0) {
            error = "Error reading '" + display_path(file) + "'";
            return false;
        }
        interleaved.resize(static_cast<size_t>(done) * channels);
    } else {
        interleaved.resize(static_cast<size_t>(frames) * channels);
        got = frames > 0 ? sf_readf_float(sf, interleaved.data(), frames) : 0;
        sf_close(sf);
        if (got < 0) {
            error = "Error reading '" + display_path(file) + "'";
            return false;
        }
        interleaved.resize(static_cast<size_t>(got) * channels);
    }
    return true;
}

bool read_audio_mono_float(const fs::path& file, std::vector<float>& mono,
                           int& samplerate, std::string& error) {
    std::vector<float> interleaved;
    int channel_count = 0;
    if (!read_audio_interleaved_float(file, interleaved, channel_count, samplerate, error)) {
        return false;
    }
    const size_t valid_frames =
        channel_count > 0 ? interleaved.size() / static_cast<size_t>(channel_count) : 0;
    mono.resize(valid_frames);
    if (channel_count == 1) {
        mono = std::move(interleaved);
    } else {
        // Averaging in float32 keeps the precision of the source samples.
        for (size_t i = 0; i < valid_frames; ++i) {
            const float* frame = interleaved.data() + i * static_cast<size_t>(channel_count);
            float sum = 0.0f;
            for (int c = 0; c < channel_count; ++c) sum += frame[c];
            mono[i] = sum / static_cast<float>(channel_count);
        }
    }
    return true;
}

bool read_audio_float_channels(const fs::path& file,
                               std::vector<std::vector<float>>& channels,
                               int& samplerate, std::string& error) {
    std::vector<float> interleaved;
    int channel_count = 0;
    if (!read_audio_interleaved_float(file, interleaved, channel_count, samplerate, error)) {
        return false;
    }
    const size_t valid_frames =
        channel_count > 0 ? interleaved.size() / static_cast<size_t>(channel_count) : 0;
    std::vector<std::vector<float>> out(static_cast<size_t>(channel_count));
    for (int c = 0; c < channel_count; ++c) {
        out[static_cast<size_t>(c)].resize(valid_frames);
    }
    for (size_t i = 0; i < valid_frames; ++i) {
        const float* frame = interleaved.data() + i * static_cast<size_t>(channel_count);
        for (int c = 0; c < channel_count; ++c) {
            out[static_cast<size_t>(c)][i] = frame[c];
        }
    }
    channels.swap(out);
    return true;
}

// libsndfile converts float/double samples to PCM16 by scaling to the int32
// range, rounding to nearest and keeping the high 16 bits.
static short to_pcm16(double value) {
    if (std::isnan(value)) return 0;
    if (value >= 1.0) return 32767;
    if (value <= -1.0) return -32768;
    const long long scaled = static_cast<long long>(std::llrint(value * 2147483648.0));
    long long pcm = scaled >> 16;
    if (pcm > 32767) pcm = 32767;
    if (pcm < -32768) pcm = -32768;
    return static_cast<short>(pcm);
}

// The FLAC encoder rounds to nearest (lrint) instead of flooring.
static short to_pcm16_rounded(double value) {
    if (std::isnan(value)) return 0;
    const double scaled = std::nearbyint(value * 32768.0);
    if (scaled >= 32767.0) return 32767;
    if (scaled <= -32768.0) return -32768;
    return static_cast<short>(scaled);
}

// Bulk version of to_pcm16().  llrint rounds to nearest-even, which is exactly
// what cvtpd_epi32 does with the default MXCSR, and the ">> 16" of the int32
// result is reproduced with an arithmetic shift.  NaN maps to 0 like the scalar
// helper; clamping to the int32 range before the conversion lands on the same
// clamped int16 after the shift.
#if defined(__AVX2__)
static inline __m128i pcm16_from_pd(__m256d x) {
    const __m256d vscale = _mm256_set1_pd(2147483648.0);
    const __m256d vmax = _mm256_set1_pd(2147483647.0);
    const __m256d vmin = _mm256_set1_pd(-2147483648.0);
    __m256d v = _mm256_mul_pd(x, vscale);
    v = _mm256_and_pd(v, _mm256_cmp_pd(x, x, _CMP_ORD_Q));  // NaN -> 0
    v = _mm256_max_pd(_mm256_min_pd(v, vmax), vmin);
    return _mm_srai_epi32(_mm256_cvtpd_epi32(v), 16);
}

static void to_pcm16_bulk(const double* src, short* dst, size_t count) {
    size_t i = 0;
    for (; i + 8 <= count; i += 8) {
        const __m128i s0 = pcm16_from_pd(_mm256_loadu_pd(src + i));
        const __m128i s1 = pcm16_from_pd(_mm256_loadu_pd(src + i + 4));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), _mm_packs_epi32(s0, s1));
    }
    for (; i < count; ++i) dst[i] = to_pcm16(src[i]);
}

static void to_pcm16_bulk_f32(const float* src, short* dst, size_t count) {
    size_t i = 0;
    for (; i + 8 <= count; i += 8) {
        const __m128 f0 = _mm_loadu_ps(src + i);
        const __m128 f1 = _mm_loadu_ps(src + i + 4);
        const __m128i s0 = pcm16_from_pd(_mm256_cvtps_pd(f0));
        const __m128i s1 = pcm16_from_pd(_mm256_cvtps_pd(f1));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), _mm_packs_epi32(s0, s1));
    }
    for (; i < count; ++i) dst[i] = to_pcm16(static_cast<double>(src[i]));
}
#endif

bool write_audio_double(const fs::path& file, const std::vector<double>& interleaved,
                        int channels, int samplerate, std::string& error) {
    int format = 0;
    bool lossy = false;
    if (!format_for_path(file, format, lossy, error)) return false;

    SF_INFO sf_info{};
    sf_info.samplerate = samplerate;
    sf_info.channels = channels;
    sf_info.format = format;
    SNDFILE* sf = open_write(file, sf_info);
    if (!sf) {
        error = "Error opening '" + display_path(file) + "': " + sf_error_string();
        return false;
    }
    const sf_count_t frames = static_cast<sf_count_t>(
        channels > 0 ? interleaved.size() / static_cast<size_t>(channels) : 0);
    sf_count_t written = 0;
    int close_err = 0;
    if (lossy) {
        std::vector<float> buf(interleaved.size());
        for (size_t i = 0; i < interleaved.size(); ++i) {
            buf[i] = static_cast<float>(interleaved[i]);
        }
        written = sf_writef_float(sf, buf.data(), frames);
        close_err = sf_close(sf);
    } else {
        const bool round_to_nearest = (format & SF_FORMAT_TYPEMASK) == SF_FORMAT_FLAC;
        std::vector<short> pcm(interleaved.size());
#if defined(__AVX2__)
        if (!round_to_nearest) {
            to_pcm16_bulk(interleaved.data(), pcm.data(), interleaved.size());
        } else
#endif
        {
            for (size_t i = 0; i < interleaved.size(); ++i) {
                pcm[i] = round_to_nearest ? to_pcm16_rounded(interleaved[i])
                                          : to_pcm16(interleaved[i]);
            }
        }
        written = sf_writef_short(sf, pcm.data(), frames);
        close_err = sf_close(sf);
    }
    if (written != frames || close_err != 0) {
        error = "Error writing '" + display_path(file) + "': " + sf_error_string();
        return false;
    }
    return true;
}

bool write_audio_float_mono(const fs::path& file, const std::vector<float>& mono,
                            int samplerate, std::string& error) {
    int format = 0;
    bool lossy = false;
    if (!format_for_path(file, format, lossy, error)) return false;

    SF_INFO sf_info{};
    sf_info.samplerate = samplerate;
    sf_info.channels = 1;
    sf_info.format = format;
    SNDFILE* sf = open_write(file, sf_info);
    if (!sf) {
        error = "Error opening '" + display_path(file) + "': " + sf_error_string();
        return false;
    }
    const sf_count_t frames = static_cast<sf_count_t>(mono.size());
    sf_count_t written = 0;
    int close_err = 0;
    if (lossy) {
        written = sf_writef_float(sf, mono.data(), frames);
        close_err = sf_close(sf);
    } else {
        std::vector<short> pcm(mono.size());
#if defined(__AVX2__)
        to_pcm16_bulk_f32(mono.data(), pcm.data(), mono.size());
#else
        for (size_t i = 0; i < mono.size(); ++i) pcm[i] = to_pcm16(mono[i]);
#endif
        written = sf_writef_short(sf, pcm.data(), frames);
        close_err = sf_close(sf);
    }
    if (written != frames || close_err != 0) {
        error = "Error writing '" + display_path(file) + "': " + sf_error_string();
        return false;
    }
    return true;
}

}  // namespace fap
