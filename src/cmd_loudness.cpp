#include <algorithm>
#include <atomic>
#include <cmath>
#include <iostream>

#include "audio.hpp"
#include "cli.hpp"
#include "commands.hpp"
#include "common.hpp"
#include "dsp.hpp"
#include "log.hpp"
#include "parallel.hpp"
#include "progress.hpp"

namespace fap {

std::string loudness_norm_help() {
    return build_help(
        "Usage: " + program_name() + " loudness-norm [OPTIONS] INPUT_DIR OUTPUT_DIR",
        "Perform loudness normalization (ITU-R BS.1770-4) on audio files.",
        {{"--recursive / --no-recursive", "Search recursively"},
         {"--overwrite / --no-overwrite", "Overwrite existing files"},
         {"--clean / --no-clean", "Clean output directory before processing"},
         {"--peak FLOAT", "Peak normalize audio to -1 dB  [default: -1.0]"},
         {"--hard-clip / --no-hard-clip", "Clip peaks instead of limiting"},
         {"--loudness FLOAT", "Loudness normalize audio to -23 dB LUFS  [default: -23.0]"},
         {"--block-size FLOAT",
          "Block size for loudness measurement, unit is second  [default: 0.4]"},
         {"--num-workers INTEGER",
          "Number of workers to use for processing, defaults to number of CPU cores  "
          "[default: " +
              std::to_string(default_workers()) + "]"},
         {"--help", "Show this message and exit."}});
}

int cmd_loudness_norm(const std::vector<std::string>& args) {
    bool recursive = true;
    bool overwrite = false;
    bool clean = false;
    bool hard_clip = false;
    double peak = -1.0;
    double loudness = -23.0;
    double block_size = 0.400;
    long long num_workers = default_workers();
    std::vector<std::string> positional;

    const std::string usage =
        "Usage: " + program_name() + " loudness-norm [OPTIONS] INPUT_DIR OUTPUT_DIR";
    const std::string try_hint = program_name() + " loudness-norm --help";

    try {
        for (size_t i = 0; i < args.size(); ++i) {
            const std::string& a = args[i];
            if (a == "--help") {
                std::cout << loudness_norm_help();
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
            } else if (a == "--hard-clip") {
                hard_clip = true;
            } else if (a == "--no-hard-clip") {
                hard_clip = false;
            } else if (a == "--peak" || starts_with(a, "--peak=")) {
                peak = parse_float_option(option_value(args, i, "--peak"), "--peak");
            } else if (a == "--loudness" || starts_with(a, "--loudness=")) {
                loudness =
                    parse_float_option(option_value(args, i, "--loudness"), "--loudness");
            } else if (a == "--block-size" || starts_with(a, "--block-size=")) {
                block_size =
                    parse_float_option(option_value(args, i, "--block-size"), "--block-size");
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
        if (positional.size() == 1) throw CliError("Missing argument 'OUTPUT_DIR'.");
        if (positional.size() > 2) {
            throw CliError("Got unexpected extra argument (" + positional[2] + ")");
        }
        require_existing_directory(positional[0], "INPUT_DIR");
        reject_existing_file(positional[1], "OUTPUT_DIR");
    } catch (const CliError& e) {
        fail_usage(usage, try_hint, e.what());
    }


    const fs::path input_dir = from_utf8(positional[0]);
    const fs::path output_dir = from_utf8(positional[1]);
    const std::string in_norm = lower_ascii(display_path(input_dir.lexically_normal()));
    const std::string out_norm = lower_ascii(display_path(output_dir.lexically_normal()));
    if (in_norm == out_norm && clean) {
        log_msg(Level::Error, "fish_audio_preprocess.cli.loudness_norm", "loudness_norm", 68,
                "You are trying to clean the input directory, aborting");
        return 0;
    }

    make_dirs(output_dir, clean);

    std::vector<FileEntry> files = list_audio_files(input_dir, audio_extensions(), recursive);
    log_msg(Level::Info, "fish_audio_preprocess.cli.loudness_norm", "loudness_norm", 74,
            "Found " + std::to_string(files.size()) + " files, normalizing loudness");

    std::atomic<long long> skipped{0};
    std::atomic<long long> done{0};
    const int workers =
        static_cast<int>(std::min<long long>(std::max<long long>(num_workers, 1), 64));
    ProgressBar progress("Processing", static_cast<long long>(files.size()));
    try {
        parallel_for(files.size(), workers, [&](size_t index) {
            const FileEntry& entry = files[index];
            const fs::path new_file = output_dir / entry.rel;
            if (!path_exists(new_file.parent_path())) {
                std::error_code ec;
                fs::create_directories(new_file.parent_path(), ec);
            }
            if (path_exists(new_file) && !overwrite) {
                ++skipped;
                progress.update(++done);
                return;
            }

            std::vector<double> audio;
            int channels = 0;
            int rate = 0;
            std::string error;
            if (!read_audio_double(entry.full, audio, channels, rate, error)) {
                throw std::runtime_error(error);
            }
            const size_t frames = channels > 0 ? audio.size() / channels : 0;
            if (frames < block_size * rate) {
                throw ValueError("Audio must have length greater than the block size.");
            }
            if (channels > 5) {
                throw ValueError("Audio must have five channels or less.");
            }

            LimitInfo limit_info;
            audio = loudness_normalize(std::move(audio), channels, rate, peak, loudness,
                                       block_size, hard_clip, limit_info);
            if (limit_info.limited) {
                log_msg(Level::Warning, "fish_audio_preprocess.utils.loudness_norm",
                        "loudness_norm", 33,
                        to_utf8(entry.rel.filename()) +
                            ": Possible clipped samples in output. (" +
                            strfmt("%.3f", limit_info.first_second) + "-" +
                            strfmt("%.3f", limit_info.last_second) + " s)");
            }
            if (!write_audio_double(new_file, audio, channels, rate, error)) {
                throw std::runtime_error(error);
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

    log_msg(Level::Info, "fish_audio_preprocess.cli.loudness_norm", "loudness_norm", 102,
            "Done!");
    log_msg(Level::Info, "fish_audio_preprocess.cli.loudness_norm", "loudness_norm", 103,
            "Total: " + std::to_string(files.size()) +
                ", Skipped: " + std::to_string(skipped.load()));
    log_msg(Level::Info, "fish_audio_preprocess.cli.loudness_norm", "loudness_norm", 104,
            "Output directory: " + display_path(output_dir));
    return 0;
}

}  // namespace fap
