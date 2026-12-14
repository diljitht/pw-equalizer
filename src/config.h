// SPDX-License-Identifier: GPL-3.0-or-later
// Settings and presets in JamesDSP's "key=value" .conf format.
#pragma once

#include "dsp.h"

#include <string>
#include <vector>

namespace config {

std::string dir();                           // ~/.config/pw-equalizer
std::string presetDir();                     // ~/.config/pw-equalizer/presets
std::string jamesdspDir();                   // ~/.config/jamesdsp

// Overlays the equalizer keys found in the file on top of params.
bool load(const std::string &path, dsp::Params &params);
bool save(const std::string &path, const dsp::Params &params);

// Own presets, then JamesDSP's presets with names not already taken.
std::vector<std::string> userPresets();
std::string presetPath(const std::string &name); // empty if there is no such file

} // namespace config
