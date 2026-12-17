#pragma once

#include <set>
#include <string>
#include <vector>

#include "common.hpp"

namespace fap {

struct AudioInfo {
    long long frames = 0;
    int samplerate = 0;
    int channels = 0;
};

// Extensions the commands look at.
const std::set<std::string>& audio_extensions();

struct FileEntry {
    fs::path full;
    fs::path rel;
};

// Extension filtered listing, sorted by case folded relative path.
std::vector<FileEntry> list_audio_files(const fs::path& root,
                                        const std::set<std::string>& extensions,
                                        bool recursive);

bool audio_info(const fs::path& file, AudioInfo& info, std::string& error);

// Reads all samples as interleaved float64.
bool read_audio_double(const fs::path& file, std::vector<double>& interleaved,
                       int& channels, int& samplerate, std::string& error);

// float32 samples averaged across channels.  Returns false and fills `error` on
// failure.
bool read_audio_mono_float(const fs::path& file, std::vector<float>& mono,
                           int& samplerate, std::string& error);

// Reads all channels as float32, keeping them separate: the pitch analysis must
// combine channels at the autocorrelation level, not average them.
bool read_audio_float_channels(const fs::path& file,
                               std::vector<std::vector<float>>& channels,
                               int& samplerate, std::string& error);

// Writes audio using the container implied by the file extension (WAV / AIFF /
// FLAC -> PCM_16, OGG -> Vorbis, MP3 -> MPEG Layer III).
bool write_audio_double(const fs::path& file, const std::vector<double>& interleaved,
                        int channels, int samplerate, std::string& error);
bool write_audio_float_mono(const fs::path& file, const std::vector<float>& mono,
                            int samplerate, std::string& error);

// Helpers shared by the commands.
std::string sf_error_string();
std::string suffix_of(const fs::path& p);

}  // namespace fap
