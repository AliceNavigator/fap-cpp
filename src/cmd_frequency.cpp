#include <cmath>
#include <iostream>
#include <map>
#include <thread>

#include "audio.hpp"
#include "cli.hpp"
#include "commands.hpp"
#include "common.hpp"
#include "log.hpp"
#include "parallel.hpp"
#include "pitch.hpp"
#include "plot.hpp"
#include "progress.hpp"

namespace fap {

std::string frequency_help() {
    return build_help(
        "Usage: " + program_name() + " frequency [OPTIONS] INPUT_DIR",
        "Get the frequency of all audio files in a directory",
        {{"--recursive / --no-recursive", "Search recursively"},
         {"--visualize / --no-visualize", "Visualize the distribution"},
         {"--num-workers INTEGER", "Number of workers for parallel processing"},
         {"--help", "Show this message and exit."}});
}

int cmd_frequency(const std::vector<std::string>& args) {
    bool recursive = true;
    bool visualize = true;
    long long num_workers = default_workers();
    std::vector<std::string> positional;

    const std::string usage = "Usage: " + program_name() + " frequency [OPTIONS] INPUT_DIR";
    const std::string try_hint = program_name() + " frequency --help";

    try {
        for (size_t i = 0; i < args.size(); ++i) {
            const std::string& a = args[i];
            if (a == "--help") {
                std::cout << frequency_help();
                return 0;
            } else if (a == "--recursive") {
                recursive = true;
            } else if (a == "--no-recursive") {
                recursive = false;
            } else if (a == "--visualize") {
                visualize = true;
            } else if (a == "--no-visualize") {
                visualize = false;
            } else if (a == "--num-workers" || starts_with(a, "--num-workers=")) {
                num_workers = parse_int_option(option_value(args, i, "--num-workers"),
                                               "--num-workers");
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
    (void)num_workers;

    const fs::path input_dir = from_utf8(positional[0]);
    std::vector<FileEntry> files =
        list_audio_files(input_dir, std::set<std::string>{".wav"}, recursive);

    log_msg(Level::Info, "fish_audio_preprocess.cli.frequency", "frequency", 69,
            "Found " + std::to_string(files.size()) + " files, calculating frequency");

    std::map<int, long long> counter;  // midi note -> frame count
    std::mutex merge_mutex;

    const int workers =
        static_cast<int>(std::min<long long>(std::max<long long>(num_workers, 1), 64));
    const unsigned int hardware_threads = std::thread::hardware_concurrency();
    const int intra_threads = std::max(
        1, std::min(workers, hardware_threads > 0 ? static_cast<int>(hardware_threads)
                                                  : workers));
    ProgressBar progress("Collecting infos", static_cast<long long>(files.size()));
    std::atomic<long long> done{0};

    auto analyze_file = [&](size_t index, int pitch_threads) {
        const FileEntry& entry = files[index];
        std::vector<std::vector<float>> channels;
        int rate = 0;
        std::string error;
        if (!read_audio_float_channels(entry.full, channels, rate, error)) {
            throw std::runtime_error(error);
        }
        std::map<int, long long> local;
        // The pitch tracker combines channels at the autocorrelation level, so
        // it needs them all rather than a mono mix.
        std::vector<double> pitches =
            pitch_track(channels, rate, 40.0, 1600.0, 0.6, pitch_threads);

        for (double f0 : pitches) {
            if (!(f0 > 0.0) || !std::isfinite(f0)) continue;
            const double midi_value = 12.0 * (std::log2(f0) - std::log2(440.0)) + 69.0;
            ++local[static_cast<int>(py_round(midi_value))];
        }
        {
            std::lock_guard<std::mutex> lock(merge_mutex);
            for (const auto& item : local) counter[item.first] += item.second;
        }
        progress.update(++done);
    };

    try {
        // With only a handful of long files, per-frame threading beats leaving
        // most cores idle; with more files, file-level parallelism is better.
        // The crossover is roughly workers/2 because one sound does not scale
        // perfectly to all cores.
        const size_t intra_limit =
            std::max<size_t>(1, static_cast<size_t>(workers) / 2);
        if (files.size() <= intra_limit) {
            for (size_t index = 0; index < files.size(); ++index) {
                analyze_file(index, intra_threads);
            }
        } else {
            parallel_for(files.size(), workers, [&](size_t index) {
                analyze_file(index, 1);
            });
        }
    } catch (const std::exception& e) {
        progress.close();
        std::fprintf(stderr, "Error: %s\n", e.what());
        return 1;
    }
    progress.close();

    std::vector<std::pair<int, long long>> by_count;
    by_count.reserve(counter.size());
    for (const auto& item : counter) by_count.emplace_back(item.first, item.second);
    std::stable_sort(by_count.begin(), by_count.end(),
                     [](const std::pair<int, long long>& a,
                        const std::pair<int, long long>& b) {
                         if (a.second != b.second) return a.second > b.second;
                         return a.first < b.first;
                     });

    for (const auto& item : by_count) {
        log_msg(Level::Info, "fish_audio_preprocess.cli.frequency", "frequency", 85,
                note_from_midi(item.first) + ": " + std::to_string(item.second));
    }

    if (visualize && !counter.empty()) {
        long long total = 0;
        for (const auto& item : counter) total += item.second;

        BarChart chart;
        chart.title = "Notes distribution";
        chart.x_label = "Notes";
        chart.y_label = "Count";
        for (const auto& item : counter) {  // std::map iterates in pitch order
            chart.labels.push_back(note_from_midi(item.first));
            chart.values.push_back(static_cast<double>(item.second));
            chart.value_labels.push_back(
                strfmt("%.2f %%", 100.0 * static_cast<double>(item.second) / total));
        }
        chart.rotate_x_labels = true;
        chart.label_every_bar = true;

        if (!show_bar_chart(chart)) {
            log_msg(Level::Warning, "fish_audio_preprocess.cli.frequency", "frequency", 87,
                    "Unable to open the visualization window; skipping plot.");
        }
    }
    return 0;
}

}  // namespace fap
