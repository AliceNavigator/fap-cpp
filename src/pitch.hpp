#pragma once

#include <string>
#include <vector>

namespace fap {

// Autocorrelation pitch tracker following Praat's "To Pitch (ac)" with the
// analysis settings the commands use (0.75/floor time step, 3/floor window).
// Returns one frequency per analysis frame, 0.0 for unvoiced frames.
//
// `threads` parallelizes the independent frame analyses of one sound, the way
// Praat threads a single sound.
std::vector<double> pitch_track(const std::vector<float>& audio, int rate,
                                double pitch_floor = 40.0, double pitch_ceiling = 1600.0,
                                double voicing_threshold = 0.6, int threads = 1,
                                std::vector<double>* strengths = nullptr);

// Same, but preserving channels: Praat computes one autocorrelation per channel
// and sums the power spectra (it does not average the waveforms).
std::vector<double> pitch_track(const std::vector<std::vector<float>>& channels, int rate,
                                double pitch_floor = 40.0, double pitch_ceiling = 1600.0,
                                double voicing_threshold = 0.6, int threads = 1,
                                std::vector<double>* strengths = nullptr);

// MIDI note number to note name (UTF-8 sharp sign).
std::string note_from_midi(int midi);

// Frequency to note name, A4 = 440 Hz (UTF-8 sharp sign).
std::string hz_to_note(double hz);

}  // namespace fap
