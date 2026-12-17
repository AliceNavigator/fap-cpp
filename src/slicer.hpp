#pragma once

#include <vector>

namespace fap {

struct SliceOptions {
    double min_duration = 5.0;
    double max_duration = 30.0;
    double min_silence_duration = 0.3;
    int top_db = -40;
    int hop_length = 10;
    double max_silence_kept = 0.5;
    bool merge_short = false;
};

// OpenVPI style silence slicer.  `audio` is mono float32.
std::vector<std::vector<float>> slice_audio_v2(const std::vector<float>& audio, int rate,
                                               const SliceOptions& options);

}  // namespace fap
