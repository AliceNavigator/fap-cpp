#pragma once

#include <string>
#include <vector>

namespace fap {

int cmd_length(const std::vector<std::string>& args);
int cmd_frequency(const std::vector<std::string>& args);
int cmd_loudness_norm(const std::vector<std::string>& args);
int cmd_slice_audio_v2(const std::vector<std::string>& args);

std::string group_help();
std::string length_help();
std::string frequency_help();
std::string loudness_norm_help();
std::string slice_audio_v2_help();

}  // namespace fap
