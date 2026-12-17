#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <shellapi.h>
#endif

#include "cli.hpp"
#include "commands.hpp"
#include "common.hpp"
#include "log.hpp"

namespace fap {
namespace {

std::vector<std::string> get_utf8_args() {
    std::vector<std::string> out;
#if defined(_WIN32)
    int argc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!wargv) return out;
    auto to_utf8_wide = [](const wchar_t* w) {
        int len = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
        if (len <= 0) return std::string();
        std::string s(static_cast<size_t>(len - 1), '\0');
        WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), len, nullptr, nullptr);
        return s;
    };
    for (int i = 0; i < argc; ++i) out.push_back(to_utf8_wide(wargv[i]));
    LocalFree(wargv);
#else
#error "This build targets Windows (MinGW-w64)."
#endif
    return out;
}

std::string base_name(const std::string& path) {
    const auto pos = path.find_last_of("\\/");
    return pos == std::string::npos ? path : path.substr(pos + 1);
}

}  // namespace

std::string group_help() {
    std::string out = "Usage: " + program_name() + " [OPTIONS] COMMAND [ARGS]...\n\n";
    out += "  An audio preprocessing CLI.\n\n";
    out += "Options:\n";
    out += format_option_table({{"--debug / --no-debug", ""},
                                {"--help", "Show this message and exit."}});
    out += "\nCommands:\n";
    out += format_option_table(
        {{"frequency", "Get the frequency of all audio files in a directory"},
         {"length", "Get the length of all audio files in a directory"},
         {"loudness-norm", "Perform loudness normalization (ITU-R BS.1770-4) on..."},
         {"slice-audio-v2", "(OpenVPI version) Slice audio files into smaller chunks..."}});
    return out;
}

}  // namespace fap

int main(int argc, char** argv) {
#if defined(_WIN32)
    SetProcessDPIAware();
#endif
    (void)argc;
    (void)argv;

    using namespace fap;
    const std::vector<std::string> args = get_utf8_args();
    if (!args.empty()) set_program_name(base_name(args[0]));

    const std::string group_usage =
        "Usage: " + program_name() + " [OPTIONS] COMMAND [ARGS]...";
    const std::string group_try = program_name() + " --help";

    bool debug = false;
    size_t i = 1;
    for (; i < args.size(); ++i) {
        const std::string& a = args[i];
        if (a == "--help") {
            std::cout << group_help();
            return 0;
        } else if (a == "--debug") {
            debug = true;
        } else if (a == "--no-debug") {
            debug = false;
        } else if (is_option_token(a)) {
            const auto eq = a.find('=');
            fail_usage(group_usage, group_try,
                       "No such option: " + (eq == std::string::npos ? a : a.substr(0, eq)));
        } else {
            break;
        }
    }

    if (i >= args.size()) {
        std::cout << group_help();
        return 0;
    }

    if (debug) {
        log_msg(Level::Info, "__main__", "cli", 19, "Debug mode is on");
    }

    const std::string command = args[i];
    const std::vector<std::string> rest(args.begin() + static_cast<long long>(i) + 1, args.end());

    if (command == "length") return cmd_length(rest);
    if (command == "frequency") return cmd_frequency(rest);
    if (command == "loudness-norm") return cmd_loudness_norm(rest);
    if (command == "slice-audio-v2") return cmd_slice_audio_v2(rest);

    fail_usage(group_usage, group_try, "No such command '" + command + "'.");
    return 2;
}
