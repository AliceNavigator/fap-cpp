#include "cli.hpp"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace fap {
namespace {

std::string g_program_name = "fap.exe";

// Path as it appears in the "Invalid value for ..." messages: single quoted,
// with quotes and backslashes escaped.
std::string repr_path(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\\') {
            out += "\\\\";
        } else if (c == '\'') {
            out += "\\'";
        } else {
            out += c;
        }
    }
    out += "'";
    return out;
}

}  // namespace

std::string program_name() { return g_program_name; }
void set_program_name(const std::string& name) {
    if (!name.empty()) g_program_name = name;
}

bool starts_with(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

bool is_option_token(const std::string& token) {
    return token.size() > 1 && token[0] == '-';
}

std::string wrap_text(const std::string& text, size_t width) {
    std::string out;
    std::string line;
    size_t i = 0;
    while (i < text.size()) {
        const size_t sep_start = i;
        while (i < text.size() && text[i] == ' ') ++i;
        const size_t sep = i - sep_start;
        const size_t word_start = i;
        while (i < text.size() && text[i] != ' ') ++i;
        if (word_start == i) break;
        const std::string word = text.substr(word_start, i - word_start);
        if (line.empty()) {
            line = word;
        } else if (line.size() + sep + word.size() <= width) {
            line += std::string(sep, ' ');
            line += word;
        } else {
            out += line;
            out += '\n';
            line = word;
        }
    }
    out += line;
    return out;
}

std::string format_option_table(const std::vector<HelpOption>& options) {
    constexpr size_t kWidth = 78;
    size_t max_left = 0;
    for (const auto& row : options) max_left = std::max(max_left, row.left.size());
    const size_t cap = std::min<size_t>(max_left, 30);
    const size_t first_col = cap + 2;
    const size_t help_col = 2 + first_col;
    const size_t text_width = kWidth - help_col;

    std::string out;
    for (const auto& row : options) {
        out += "  ";
        out += row.left;
        if (row.help.empty()) {
            out += '\n';
            continue;
        }
        if (row.left.size() > cap) {
            out += '\n';
            out += std::string(help_col, ' ');
        } else {
            out += std::string(help_col - 2 - row.left.size(), ' ');
        }
        const std::string wrapped = wrap_text(row.help, text_width);
        size_t line_start = 0;
        bool first_line = true;
        while (line_start <= wrapped.size()) {
            size_t nl = wrapped.find('\n', line_start);
            const std::string line =
                wrapped.substr(line_start, nl == std::string::npos ? std::string::npos
                                                                   : nl - line_start);
            if (!first_line) out += std::string(help_col, ' ');
            out += line;
            out += '\n';
            first_line = false;
            if (nl == std::string::npos) break;
            line_start = nl + 1;
        }
    }
    return out;
}

std::string build_help(const std::string& usage, const std::string& description,
                       const std::vector<HelpOption>& options) {
    std::string out = usage;
    out += "\n\n";
    if (!description.empty()) {
        out += "  ";
        out += description;
        out += "\n\n";
    }
    out += "Options:\n";
    out += format_option_table(options);
    return out;
}

void fail_usage(const std::string& usage, const std::string& try_hint,
                const std::string& message) {
    std::fprintf(stderr, "%s\n", usage.c_str());
    std::fprintf(stderr, "Try '%s' for help.\n\n", try_hint.c_str());
    std::fprintf(stderr, "Error: %s\n", message.c_str());
    std::exit(2);
}

double parse_float_option(const std::string& text, const std::string& option) {
    const char* begin = text.c_str();
    char* end = nullptr;
    errno = 0;
    const double value = std::strtod(begin, &end);
    while (end && *end && std::isspace(static_cast<unsigned char>(*end))) ++end;
    if (end == begin || (end && *end != '\0') || errno == ERANGE) {
        throw CliError("Invalid value for '" + option + "': '" + text +
                       "' is not a valid float.");
    }
    return value;
}

long long parse_int_option(const std::string& text, const std::string& option) {
    const char* begin = text.c_str();
    char* end = nullptr;
    errno = 0;
    const long long value = std::strtoll(begin, &end, 10);
    while (end && *end && std::isspace(static_cast<unsigned char>(*end))) ++end;
    if (end == begin || (end && *end != '\0') || errno == ERANGE) {
        throw CliError("Invalid value for '" + option + "': '" + text +
                       "' is not a valid integer.");
    }
    return value;
}

std::string option_value(const std::vector<std::string>& args, size_t& i,
                         const std::string& option) {
    const std::string& token = args[i];
    const auto eq = token.find('=');
    if (eq != std::string::npos) return token.substr(eq + 1);
    if (option.size() == 2 && token.size() > 2 && token[0] == '-' && token[1] != '-' &&
        token.compare(0, 2, option) == 0) {
        // Attached value for a short option: -l2.5
        return token.substr(2);
    }
    if (i + 1 >= args.size()) {
        throw CliError("Option '" + option + "' requires an argument.");
    }
    return args[++i];
}

int default_workers() {
    const unsigned int n = std::thread::hardware_concurrency();
    return n > 0 ? static_cast<int>(n) : 1;
}

void require_existing_directory(const std::string& value, const std::string& arg_name) {
    const fs::path p = from_utf8(value);
    std::error_code ec;
    if (!fs::exists(p, ec)) {
        throw CliError("Invalid value for '" + arg_name + "': Directory " +
                       repr_path(value) + " does not exist.");
    }
    if (!fs::is_directory(p, ec)) {
        throw CliError("Invalid value for '" + arg_name + "': Directory " +
                       repr_path(value) + " is a file.");
    }
}

void reject_existing_file(const std::string& value, const std::string& arg_name) {
    const fs::path p = from_utf8(value);
    std::error_code ec;
    if (fs::is_regular_file(p, ec)) {
        throw CliError("Invalid value for '" + arg_name + "': Directory " +
                       repr_path(value) + " is a file.");
    }
}

}  // namespace fap
