#include <atomic>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <map>

#include "audio.hpp"
#include "cli.hpp"
#include "commands.hpp"
#include "common.hpp"
#include "log.hpp"
#include "parallel.hpp"
#include "plot.hpp"
#include "progress.hpp"

namespace fap {

std::string length_help() {
    return build_help(
        "Usage: " + program_name() + " length [OPTIONS] INPUT_DIR",
        "Get the length of all audio files in a directory",
        {{"--recursive / --no-recursive", "Search recursively"},
         {"--visualize / --no-visualize", "Visualize the distribution"},
         {"--accurate / --no-accurate", "Use accurate mode for duration calculation"},
         {"-l, --long-threshold FLOAT", "Threshold for long files"},
         {"-s, --short-threshold FLOAT", "Threshold for short files"},
         {"-w, --num-workers INTEGER", "Number of workers for parallel processing"},
         {"--help", "Show this message and exit."}});
}

int cmd_length(const std::vector<std::string>& args) {
    bool recursive = true;
    bool visualize = false;
    bool accurate = false;
    bool has_long = false;
    bool has_short = false;
    double long_threshold = 0.0;
    double short_threshold = 0.0;
    long long num_workers = 10;
    std::vector<std::string> positional;

    const std::string usage = "Usage: " + program_name() + " length [OPTIONS] INPUT_DIR";
    const std::string try_hint = program_name() + " length --help";

    try {
        for (size_t i = 0; i < args.size(); ++i) {
            const std::string& a = args[i];
            if (a == "--help") {
                std::cout << length_help();
                return 0;
            } else if (a == "--recursive") {
                recursive = true;
            } else if (a == "--no-recursive") {
                recursive = false;
            } else if (a == "--visualize") {
                visualize = true;
            } else if (a == "--no-visualize") {
                visualize = false;
            } else if (a == "--accurate") {
                accurate = true;
            } else if (a == "--no-accurate") {
                accurate = false;
            } else if (a == "-l" || a == "--long-threshold" ||
                       starts_with(a, "--long-threshold=") ||
                       (a.size() > 2 && a.compare(0, 2, "-l") == 0)) {
                long_threshold = parse_float_option(option_value(args, i, "-l"),
                                                    "--long-threshold");
                has_long = true;
            } else if (a == "-s" || a == "--short-threshold" ||
                       starts_with(a, "--short-threshold=") ||
                       (a.size() > 2 && a.compare(0, 2, "-s") == 0)) {
                short_threshold = parse_float_option(option_value(args, i, "-s"),
                                                     "--short-threshold");
                has_short = true;
            } else if (a == "-w" || a == "--num-workers" ||
                       starts_with(a, "--num-workers=") ||
                       (a.size() > 2 && a.compare(0, 2, "-w") == 0)) {
                num_workers = parse_int_option(option_value(args, i, "-w"), "--num-workers");
            } else if (is_option_token(a)) {
                const auto eq = a.find('=');
                throw CliError("No such option: " +
                               (eq == std::string::npos ? a : a.substr(0, eq)));
            } else {
                positional.push_back(a);
            }
        }

        if (positional.empty()) throw CliError("Missing argument 'INPUT_DIR'.");
        if (positional.size() > 1) {
            throw CliError("Got unexpected extra argument (" + positional[1] + ")");
        }
        require_existing_directory(positional[0], "INPUT_DIR");
    } catch (const CliError& e) {
        fail_usage(usage, try_hint, e.what());
    }
    (void)accurate;

    const fs::path input_dir = from_utf8(positional[0]);
    std::vector<FileEntry> files = list_audio_files(input_dir, audio_extensions(), recursive);

    log_msg(Level::Info, "fish_audio_preprocess.cli.length", "length", 85,
            "Found " + std::to_string(files.size()) + " files, calculating length");

    struct Info {
        long long frames = 0;
        int samplerate = 0;
        double duration = 0.0;
        fs::path rel;
    };
    std::vector<Info> slots(files.size());
    std::vector<char> readable(files.size(), 0);

    const int workers = static_cast<int>(std::min<long long>(std::max<long long>(num_workers, 1), 64));
    ProgressBar progress("Processing", static_cast<long long>(files.size()));
    std::atomic<long long> done{0};
    parallel_for(files.size(), workers, [&](size_t index) {
        const FileEntry& entry = files[index];
        AudioInfo info;
        std::string error;
        if (!audio_info(entry.full, info, error)) {
            log_msg(Level::Warning, "fish_audio_preprocess.cli.length", "process_one", 19,
                    "Error reading " + display_path(entry.full) + ": " + error);
        } else {
            const double duration = info.samplerate > 0
                                        ? static_cast<double>(info.frames) / info.samplerate
                                        : 0.0;
            slots[index] = Info{info.frames, info.samplerate, duration, entry.rel};
            readable[index] = 1;
        }
        progress.update(++done);
    });
    progress.close();

    std::vector<Info> infos;
    infos.reserve(files.size());
    for (size_t i = 0; i < files.size(); ++i) {
        if (readable[i]) infos.push_back(std::move(slots[i]));
    }

    if (infos.empty()) {
        std::fprintf(stderr, "Error: cannot calculate length statistics: no readable audio "
                             "files found\n");
        return 1;
    }

    double total_duration = 0.0;
    double max_duration = infos.front().duration;
    double min_duration = infos.front().duration;
    double total_samplerate = 0.0;
    for (const auto& info : infos) {
        total_duration += info.duration;
        max_duration = std::max(max_duration, info.duration);
        min_duration = std::min(min_duration, info.duration);
        total_samplerate += info.samplerate;
    }
    const double avg_duration = total_duration / static_cast<double>(infos.size());
    const double avg_samplerate = total_samplerate / static_cast<double>(infos.size());

    log_msg(Level::Info, "fish_audio_preprocess.cli.length", "length", 106,
            strfmt("Total duration: %.2f hours", total_duration / 3600.0));
    log_msg(Level::Info, "fish_audio_preprocess.cli.length", "length", 107,
            strfmt("Average duration: %.2f seconds", avg_duration));
    log_msg(Level::Info, "fish_audio_preprocess.cli.length", "length", 108,
            strfmt("Max duration: %.2f seconds", max_duration));
    log_msg(Level::Info, "fish_audio_preprocess.cli.length", "length", 109,
            strfmt("Min duration: %.2f seconds", min_duration));

    if (has_long) {
        std::vector<const Info*> long_files;
        for (const auto& info : infos) {
            if (info.duration > long_threshold) long_files.push_back(&info);
        }
        if (!long_files.empty()) {
            std::stable_sort(long_files.begin(), long_files.end(),
                             [](const Info* a, const Info* b) {
                                 return a->duration > b->duration;
                             });
            log_msg(Level::Warning, "fish_audio_preprocess.cli.length", "length", 118,
                    "Found " + std::to_string(long_files.size()) + " files longer than " +
                        py_float(long_threshold) + " seconds");
            for (const Info* info : long_files) {
                log_msg(Level::Warning, "fish_audio_preprocess.cli.length", "length", 122,
                        "    " + display_path(info->rel) + ": " +
                            strfmt("%.2f", info->duration));
            }
        }
    }

    if (has_short) {
        std::vector<const Info*> short_files;
        for (const auto& info : infos) {
            if (info.duration < short_threshold) short_files.push_back(&info);
        }
        if (!short_files.empty()) {
            std::stable_sort(short_files.begin(), short_files.end(),
                             [](const Info* a, const Info* b) {
                                 return a->duration < b->duration;
                             });
            log_msg(Level::Warning, "fish_audio_preprocess.cli.length", "length", 130,
                    "Found " + std::to_string(short_files.size()) + " files shorter than " +
                        py_float(short_threshold) + " seconds");
            for (const Info* info : short_files) {
                log_msg(Level::Warning, "fish_audio_preprocess.cli.length", "length", 134,
                        "    " + display_path(info->rel) + ": " +
                            strfmt("%.2f", info->duration));
            }
        }
    }

    log_msg(Level::Info, "fish_audio_preprocess.cli.length", "length", 139,
            strfmt("Average samplerate: %.2f", avg_samplerate));

    if (visualize) {
        // One bar per whole second: every file whose duration falls into
        // [n, n+1) seconds counts as duration n.
        std::map<long long, long long> bins;
        long long min_bin = 0;
        long long max_bin = 0;
        bool first = true;
        for (const auto& info : infos) {
            const long long second =
                static_cast<long long>(std::floor(info.duration + 1e-9));
            bins[second] += 1;
            if (first) {
                min_bin = max_bin = second;
                first = false;
            } else {
                min_bin = std::min(min_bin, second);
                max_bin = std::max(max_bin, second);
            }
        }

        long long step = 1;
        const long long range = max_bin - min_bin + 1;
        if (range > 240) {
            step = (range + 239) / 240;
        }

        BarChart chart;
        chart.title = strfmt("Distribution of audio lengths (Total: %lld files, %.2f hours)",
                             static_cast<long long>(infos.size()),
                             total_duration / 3600.0);
        chart.x_label = step == 1 ? "Length (seconds)"
                                  : strfmt("Length (seconds, bin = %lld s)", step);
        chart.y_label = "Count";
        for (long long bin = min_bin; bin <= max_bin; bin += step) {
            long long count = 0;
            for (long long k = bin; k < bin + step; ++k) {
                auto it = bins.find(k);
                if (it != bins.end()) count += it->second;
            }
            chart.labels.push_back(std::to_string(bin));
            chart.values.push_back(static_cast<double>(count));
        }
        chart.rotate_x_labels = false;
        if (!show_bar_chart(chart)) {
            log_msg(Level::Warning, "fish_audio_preprocess.cli.length", "length", 141,
                    "Unable to open the visualization window; skipping plot.");
        }
    }
    return 0;
}

}  // namespace fap
