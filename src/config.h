// SPDX-License-Identifier: GPL-3.0-or-later
// Settings and presets, as "key=value" .conf files.
#pragma once

#include "dsp.h"

#include <string>
#include <vector>

namespace config {

std::string dir();                           // ~/.config/pw-equalizer
std::string presetDir();                     // ~/.config/pw-equalizer/presets

// Overlays the equalizer keys found in the file on top of params.
bool load(const std::string &path, dsp::Params &params);
// Reads only the band gains; false if the file has none.
bool loadGains(const std::string &path, std::array<double, dsp::kBands> &gains);
bool save(const std::string &path, const dsp::Params &params);

// The names of the saved presets
std::vector<std::string> userPresets();
std::string presetPath(const std::string &name); // empty if there is no such file

} // namespace config
