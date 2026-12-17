#include <algorithm>
#include <atomic>
#include <iostream>

#include "audio.hpp"
#include "cli.hpp"
#include "commands.hpp"
#include "common.hpp"
#include "log.hpp"
#include "parallel.hpp"
#include "progress.hpp"
#include "slicer.hpp"

namespace fap {

std::string slice_audio_v2_help() {
    return build_help(
        "Usage: " + program_name() + " slice-audio-v2 [OPTIONS] INPUT_DIR OUTPUT_DIR",
        "(OpenVPI version) Slice audio files into smaller chunks by silence.",
        {{"--recursive / --no-recursive", "Search recursively"},
         {"--overwrite / --no-overwrite", "Overwrite existing files"},
         {"--clean / --no-clean", "Clean output directory before processing"},
         {"--num-workers INTEGER",
          "Number of workers to use for processing, defaults to number of CPU cores  "
          "[default: " +
              std::to_string(default_workers()) + "]"},
         {"--min-duration FLOAT",
          "Minimum duration of each slice  [default: 5.0]"},
         {"--max-duration FLOAT",
          "Maximum duration of each slice  [default: 30.0]"},
         {"--min-silence-duration FLOAT",
          "Minimum duration of each slice  [default: 0.3]"},
         {"--top-db INTEGER", "top_db of librosa.effects.split  [default: -40]"},
         {"--hop-length INTEGER", "hop_length of librosa.effects.split  [default: 10]"},
         {"--max-silence-kept FLOAT",
          "Maximum duration of each slice  [default: 0.5]"},
         {"--flat-layout / --no-flat-layout", "Use flat directory structure"},
         {"--merge-short / --no-merge-short", "Merge short slices automatically"},
         {"--help", "Show this message and exit."}});
}

int cmd_slice_audio_v2(const std::vector<std::string>& args) {
    bool recursive = true;
    bool overwrite = false;
    bool clean = false;
    bool flat_layout = false;
    bool merge_short = false;
    long long num_workers = default_workers();
    SliceOptions options;
    std::vector<std::string> positional;

    const std::string usage = "Usage: " + program_name() +
                              " slice-audio-v2 [OPTIONS] INPUT_DIR OUTPUT_DIR";
    const std::string try_hint = program_name() + " slice-audio-v2 --help";

    try {
        for (size_t i = 0; i < args.size(); ++i) {
            const std::string& a = args[i];
            if (a == "--help") {
                std::cout << slice_audio_v2_help();
                return 0;
            } else if (a == "--recursive") {
                recursive = true;
            } else if (a == "--no-recursive") {
                recursive = false;
            } else if (a == "--overwrite") {
                overwrite = true;
            } else if (a == "--no-overwrite") {
                overwrite = false;
            } else if (a == "--clean") {
                clean = true;
            } else if (a == "--no-clean") {
                clean = false;
            } else if (a == "--flat-layout") {
                flat_layout = true;
            } else if (a == "--no-flat-layout") {
                flat_layout = false;
            } else if (a == "--merge-short") {
                merge_short = true;
            } else if (a == "--no-merge-short") {
                merge_short = false;
            } else if (a == "--num-workers" || starts_with(a, "--num-workers=")) {
                num_workers = parse_int_option(option_value(args, i, "--num-workers"),
                                               "--num-workers");
            } else if (a == "--min-duration" || starts_with(a, "--min-duration=")) {
                options.min_duration =
                    parse_float_option(option_value(args, i, "--min-duration"),
                                       "--min-duration");
            } else if (a == "--max-duration" || starts_with(a, "--max-duration=")) {
                options.max_duration =
                    parse_float_option(option_value(args, i, "--max-duration"),
                                       "--max-duration");
            } else if (a == "--min-silence-duration" ||
                       starts_with(a, "--min-silence-duration=")) {
                options.min_silence_duration =
                    parse_float_option(option_value(args, i, "--min-silence-duration"),
                                       "--min-silence-duration");
            } else if (a == "--top-db" || starts_with(a, "--top-db=")) {
                options.top_db = static_cast<int>(
                    parse_int_option(option_value(args, i, "--top-db"), "--top-db"));
            } else if (a == "--hop-length" || starts_with(a, "--hop-length=")) {
                options.hop_length = static_cast<int>(
                    parse_int_option(option_value(args, i, "--hop-length"), "--hop-length"));
            } else if (a == "--max-silence-kept" ||
                       starts_with(a, "--max-silence-kept=")) {
                options.max_silence_kept =
                    parse_float_option(option_value(args, i, "--max-silence-kept"),
                                       "--max-silence-kept");
            } else if (is_option_token(a)) {
                const auto eq = a.find('=');
                throw CliError("No such option: " +
                               (eq == std::string::npos ? a : a.substr(0, eq)));
            } else {
                positional.push_back(a);
            }
        }
        if (positional.empty()) throw CliError("Missing argument 'INPUT_DIR'.");
        if (positional.size() == 1) throw CliError("Missing argument 'OUTPUT_DIR'.");
        if (positional.size() > 2) {
            throw CliError("Got unexpected extra argument (" + positional[2] + ")");
        }
        require_existing_directory(positional[0], "INPUT_DIR");
        reject_existing_file(positional[1], "OUTPUT_DIR");
    } catch (const CliError& e) {
        fail_usage(usage, try_hint, e.what());
    }

    options.merge_short = merge_short;

    const fs::path input_dir = from_utf8(positional[0]);
    const fs::path output_dir = from_utf8(positional[1]);

    if (flat_layout) {
        log_msg(Level::Info, "fish_audio_preprocess.cli.slice_audio", "slice_audio_v2", 230,
                "Using flat directory structure");
    }
    if (merge_short) {
        log_msg(Level::Info, "fish_audio_preprocess.cli.slice_audio", "slice_audio_v2", 233,
                "Merging short slices automatically");
    }

    const std::string in_norm = lower_ascii(display_path(input_dir.lexically_normal()));
    const std::string out_norm = lower_ascii(display_path(output_dir.lexically_normal()));
    if (in_norm == out_norm && clean) {
        log_msg(Level::Error, "fish_audio_preprocess.cli.slice_audio", "slice_audio_v2", 236,
                "You are trying to clean the input directory, aborting");
        return 0;
    }

    make_dirs(output_dir, clean);

    std::vector<FileEntry> files = list_audio_files(input_dir, audio_extensions(), recursive);
    log_msg(Level::Info, "fish_audio_preprocess.cli.slice_audio", "slice_audio_v2", 242,
            "Found " + std::to_string(files.size()) + " files, processing...");

    std::atomic<long long> skipped{0};
    std::atomic<long long> done{0};
    const int workers =
        static_cast<int>(std::min<long long>(std::max<long long>(num_workers, 1), 64));
    ProgressBar progress("Processing", static_cast<long long>(files.size()));
    try {
        parallel_for(files.size(), workers, [&](size_t index) {
            const FileEntry& entry = files[index];
            const fs::path save_path =
                output_dir / entry.rel.parent_path() / entry.rel.stem();
            if (path_exists(save_path) && !overwrite) {
                ++skipped;
                progress.update(++done);
                return;
            }

            const fs::path mkdir_target =
                flat_layout ? (output_dir / entry.rel.parent_path()) : save_path;
            if (!path_exists(mkdir_target)) {
                std::error_code ec;
                fs::create_directories(mkdir_target, ec);
            }

            std::vector<float> mono;
            int rate = 0;
            std::string error;
            if (!read_audio_mono_float(entry.full, mono, rate, error)) {
                throw std::runtime_error(error);
            }

            std::vector<std::vector<float>> chunks;
            try {
                chunks = slice_audio_v2(mono, rate, options);
            } catch (const std::exception& e) {
                throw ValueError(e.what());
            }

            for (size_t idx = 0; idx < chunks.size(); ++idx) {
                fs::path out_file;
                if (flat_layout) {
                    out_file = from_utf8(display_path(save_path) +
                                         strfmt("_%04d.wav", static_cast<int>(idx)));
                } else {
                    out_file = save_path / strfmt("%04d.wav", static_cast<int>(idx));
                }
                if (!write_audio_float_mono(out_file, chunks[idx], rate, error)) {
                    throw std::runtime_error(error);
                }
            }
            progress.update(++done);
        });
    } catch (const ValueError& e) {
        progress.close();
        std::fprintf(stderr, "ValueError: %s\n", e.what());
        return 1;
    } catch (const std::exception& e) {
        progress.close();
        std::fprintf(stderr, "Error: %s\n", e.what());
        return 1;
    }
    progress.close();

    log_msg(Level::Info, "fish_audio_preprocess.cli.slice_audio", "slice_audio_v2", 288,
            "Done!");
    log_msg(Level::Info, "fish_audio_preprocess.cli.slice_audio", "slice_audio_v2", 289,
            "Total: " + std::to_string(files.size()) +
                ", Skipped: " + std::to_string(skipped.load()));
    log_msg(Level::Info, "fish_audio_preprocess.cli.slice_audio", "slice_audio_v2", 290,
            "Output directory: " + display_path(output_dir));
    return 0;
}

}  // namespace fap
