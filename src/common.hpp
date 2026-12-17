#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace fap {

// Raised for command line usage errors.
struct CliError : std::runtime_error {
    explicit CliError(const std::string& msg) : std::runtime_error(msg) {}
};

// Runtime value errors.
struct ValueError : std::runtime_error {
    explicit ValueError(const std::string& msg) : std::runtime_error(msg) {}
};

// Python str(float) compatible formatting (shortest round-trip representation).
std::string py_float(double v);

// printf-style helper.
std::string strfmt(const char* fmt, ...);

std::string lower_ascii(std::string s);

// UTF-8 conversion helpers.  All user visible strings are UTF-8 internally.
std::string to_utf8(const fs::path& p);
fs::path from_utf8(const std::string& s);
std::string display_path(const fs::path& p);  // native separators, UTF-8

// Windows / POSIX friendly existence checks that do not throw.
bool path_exists(const fs::path& p);
bool is_directory(const fs::path& p);
bool is_regular_file(const fs::path& p);

constexpr double kPi = 3.14159265358979323846;

// Directory creation used by the CLI commands.
void make_dirs(const fs::path& path, bool clean);

// Round half to even.
inline long long py_round(double v) { return static_cast<long long>(std::nearbyint(v)); }

}  // namespace fap
