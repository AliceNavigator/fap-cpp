#pragma once

#include <string>
#include <vector>

namespace fap {

struct BarChart {
    std::string title;
    std::string x_label;
    std::string y_label;
    std::vector<std::string> labels;
    std::vector<double> values;
    // Optional per-bar annotation drawn above the bar (e.g. "14.42 %").
    std::vector<std::string> value_labels;
    bool rotate_x_labels = false;
    // When true every bar gets its own x label (the label font is shrunk to
    // fit the bar slot instead of thinning labels out).
    bool label_every_bar = false;
};

// Shows a blocking chart window (Win32 GDI).  Returns false when no window
// could be created (e.g. no interactive desktop).
bool show_bar_chart(const BarChart& chart);

}  // namespace fap
