#include "progress.hpp"

#include <cstdio>
#include <utility>
#include <cstring>

#if defined(_WIN32)
#include <io.h>
#include <windows.h>
#endif

namespace fap {
namespace {

bool stderr_is_tty() {
#if defined(_WIN32)
    return _isatty(_fileno(stderr)) != 0;
#else
    return false;
#endif
}

std::string format_duration(double seconds) {
    if (seconds < 0 || seconds != seconds) seconds = 0;
    const int total = static_cast<int>(seconds);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", total / 60, total % 60);
    return buf;
}

}  // namespace

ProgressBar::ProgressBar(std::string description, long long total)
    : description_(std::move(description)), total_(total), start_(std::chrono::steady_clock::now()) {
    is_tty_ = stderr_is_tty();
    if (total_ <= 0) {
        finished_ = true;
        return;
    }
    render(0, true, false);
}

ProgressBar::~ProgressBar() { close(); }

void ProgressBar::update(long long current) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (finished_) return;
    render(current, false, false);
}

void ProgressBar::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (finished_) return;
    render(total_, true, true);
    finished_ = true;
}

void ProgressBar::render(long long current, bool force, bool final) {
    if (current > total_) current = total_;
    if (current < 0) current = 0;
    int percent = total_ > 0 ? static_cast<int>(current * 100 / total_) : 100;
    if (!force && !final && percent == last_percent_) return;

    const double elapsed =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start_).count();
    const double rate = elapsed > 0 ? static_cast<double>(current) / elapsed : 0.0;
    const double remaining =
        (rate > 0 && current < total_) ? (total_ - current) / rate : 0.0;

    constexpr int kBarWidth = 20;
    const int filled = percent * kBarWidth / 100;
    std::string bar(static_cast<size_t>(kBarWidth), ' ');
    for (int i = 0; i < filled; ++i) bar[static_cast<size_t>(i)] = '#';

    char line[512];
    std::snprintf(line, sizeof(line), "%s: %3d%%|%s| %lld/%lld [%s<%s, %.2fit/s]",
                  description_.c_str(), percent, bar.c_str(), current, total_,
                  format_duration(elapsed).c_str(), format_duration(remaining).c_str(),
                  rate);

    if (is_tty_) {
        std::fprintf(stderr, "\r%s", line);
        if (final) std::fprintf(stderr, "\n");
    } else {
        std::fprintf(stderr, "%s\n", line);
    }
    std::fflush(stderr);
    last_percent_ = percent;
}

}  // namespace fap
