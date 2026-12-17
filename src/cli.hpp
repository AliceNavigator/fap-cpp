#pragma once

#include <string>
#include <vector>

#include "common.hpp"

namespace fap {

struct HelpOption {
    std::string left;
    std::string help;
};

// Help formatter (80 column layout, 30 char option column cap).
std::string build_help(const std::string& usage, const std::string& description,
                       const std::vector<HelpOption>& options);

// Formats a RST style "Options:" table without the header.
std::string format_option_table(const std::vector<HelpOption>& options);

std::string wrap_text(const std::string& text, size_t width);

// Writes usage + "Try ..." + error to stderr and exits with code 2.
[[noreturn]] void fail_usage(const std::string& usage, const std::string& try_hint,
                             const std::string& message);

// Value parsing with click compatible error messages.
double parse_float_option(const std::string& text, const std::string& option);
long long parse_int_option(const std::string& text, const std::string& option);

bool is_option_token(const std::string& token);
bool starts_with(const std::string& s, const std::string& prefix);

// Fetches the value for an option, supporting "--opt value", "--opt=value",
// "-o value" and "-ovalue".
std::string option_value(const std::vector<std::string>& args, size_t& i,
                         const std::string& option);

// Default worker count: one per logical CPU.
int default_workers();

// Directory argument validation; the messages are part of the CLI output.
void require_existing_directory(const std::string& value, const std::string& arg_name);
void reject_existing_file(const std::string& value, const std::string& arg_name);

std::string program_name();
void set_program_name(const std::string& name);

}  // namespace fap
