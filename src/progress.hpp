#pragma once

#include <chrono>
#include <mutex>
#include <string>

namespace fap {

// Progress output.  On a terminal it rewrites one line with '\r'; when stderr
// is a pipe it emits newline separated updates so the host UI can display them
// live.
class ProgressBar {
public:
    ProgressBar(std::string description, long long total);
    ~ProgressBar();

    void update(long long current);
    void close();

private:
    void render(long long current, bool force, bool final);

    std::string description_;
    long long total_ = 0;
    int last_percent_ = -1;
    bool finished_ = false;
    bool is_tty_ = false;
    std::chrono::steady_clock::time_point start_;
    std::mutex mutex_;
};

}  // namespace fap
