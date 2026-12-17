#include "common.hpp"

#include <cerrno>
#include <cstdlib>

#include "log.hpp"

namespace fap {

std::string strfmt(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    int n = std::vsnprintf(nullptr, 0, fmt, ap);
    va_end(ap);
    if (n < 0) {
        va_end(ap2);
        return std::string();
    }
    std::string out(static_cast<size_t>(n), '\0');
    std::vsnprintf(out.data(), out.size() + 1, fmt, ap2);
    va_end(ap2);
    return out;
}

std::string py_float(double v) {
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v > 0 ? "inf" : "-inf";
    char buf[64];
    for (int precision = 1; precision <= 17; ++precision) {
        std::snprintf(buf, sizeof(buf), "%.*g", precision, v);
        if (const char* e = std::strchr(buf, 'e')) {
            const int exp = std::atoi(e + 1);
            if (exp >= -4 && exp < 16) continue;
        }
        if (std::strtod(buf, nullptr) == v) break;
    }
    std::string s(buf);
    if (s.find('.') == std::string::npos && s.find('e') == std::string::npos &&
        s.find('E') == std::string::npos) {
        s += ".0";
    }
    return s;
}

std::string lower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string to_utf8(const fs::path& p) {
#if defined(_WIN32)
    return p.u8string();
#else
    return p.u8string();
#endif
}

fs::path from_utf8(const std::string& s) {
#if defined(_WIN32)
    return fs::u8path(s);
#else
    return fs::path(s);
#endif
}

std::string display_path(const fs::path& p) {
    std::string s = to_utf8(p);
    std::replace(s.begin(), s.end(), '/', '\\');
    return s;
}

bool path_exists(const fs::path& p) {
    std::error_code ec;
    return fs::exists(p, ec);
}

bool is_directory(const fs::path& p) {
    std::error_code ec;
    return fs::is_directory(p, ec);
}

bool is_regular_file(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

void make_dirs(const fs::path& path, bool clean) {
    if (path_exists(path)) {
        if (clean) {
            log_msg(Level::Info, "fish_audio_preprocess.utils.file", "make_dirs", 95,
                    "Cleaning output directory: " + display_path(path));
            std::error_code ec;
            fs::remove_all(path, ec);
        } else {
            log_msg(Level::Info, "fish_audio_preprocess.utils.file", "make_dirs", 98,
                    "Output directory already exists: " + display_path(path));
        }
    }
    std::error_code ec;
    fs::create_directories(path, ec);
}

}  // namespace fap
