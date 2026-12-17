#include "log.hpp"

#include "common.hpp"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <mutex>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace fap {
namespace {

const char* level_name(Level level) {
    switch (level) {
        case Level::Debug:
            return "DEBUG   ";
        case Level::Info:
            return "INFO    ";
        case Level::Warning:
            return "WARNING ";
        case Level::Error:
            return "ERROR   ";
    }
    return "INFO    ";
}

// Characters the active code page cannot represent (e.g. the sharp sign U+266F
// on a GBK system) are written as "\u266f".  Navigator Audio Toolkit decodes our
// pipe with the system code page and unescapes these sequences, so raw UTF-8
// here would be decoded as U+FFFD.
std::string encode_console_safe(const std::string& utf8) {
#if defined(_WIN32)
    if (utf8.empty()) return utf8;
    const int wide_len =
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                            nullptr, 0);
    if (wide_len <= 0) return utf8;
    std::wstring wide(static_cast<size_t>(wide_len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                        wide.data(), wide_len);

    std::string out;
    out.reserve(utf8.size());
    char buf[8];
    for (size_t i = 0; i < wide.size(); ++i) {
        const wchar_t wc = wide[i];
        if (wc >= 0 && wc < 0x80) {
            out.push_back(static_cast<char>(wc));
            continue;
        }
        unsigned int codepoint = static_cast<unsigned int>(wc);
        const bool high_surrogate =
            codepoint >= 0xD800 && codepoint <= 0xDBFF && i + 1 < wide.size();
        if (high_surrogate) {
            const unsigned int low = static_cast<unsigned int>(wide[i + 1]);
            if (low >= 0xDC00 && low <= 0xDFFF) {
                codepoint = 0x10000 + ((codepoint - 0xD800) << 10) + (low - 0xDC00);
            }
        }

        BOOL used_default = FALSE;
        const int n = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS,
                                          wide.data() + i, 1, buf,
                                          static_cast<int>(sizeof(buf)), "?",
                                          &used_default);
        if (n > 0 && !used_default) {
            out.append(buf, static_cast<size_t>(n));
        } else {
            char escape[16];
            if (codepoint <= 0xFFFF) {
                std::snprintf(escape, sizeof(escape), "\\u%04x", codepoint);
            } else {
                std::snprintf(escape, sizeof(escape), "\\U%08x", codepoint);
            }
            out += escape;
        }
        if (high_surrogate) ++i;
    }
    return out;
#else
    return utf8;
#endif
}

}  // namespace

void log_msg(Level level, const char* module, const char* function, int line,
             const std::string& message) {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const auto ms = duration_cast<milliseconds>(now.time_since_epoch()) % 1000;
    const std::time_t t = system_clock::to_time_t(now);
    std::tm tm_buf{};
#if defined(_WIN32)
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif

    const std::string line_text = strfmt(
        "%04d-%02d-%02d %02d:%02d:%02d.%03d | %s | %s:%s:%d - %s\n",
        tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday, tm_buf.tm_hour,
        tm_buf.tm_min, tm_buf.tm_sec, static_cast<int>(ms.count()), level_name(level),
        module, function, line, message.c_str());
    const std::string safe = encode_console_safe(line_text);
    static std::mutex log_mutex;
    std::lock_guard<std::mutex> lock(log_mutex);
    std::fwrite(safe.data(), 1, safe.size(), stderr);
    std::fflush(stderr);
}

}  // namespace fap
