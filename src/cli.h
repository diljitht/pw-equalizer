// SPDX-License-Identifier: GPL-3.0-or-later
// Everything the interfaces can change, as command line options.
#pragma once

#include "client.h"

namespace cli {

struct Action {
    enum Kind { Status, List, Enable, Disable, Toggle, Preset, Gains, Band, Save, Delete, Visualizer };
    Kind kind = Status;
    std::string name;                        // Preset, Save, Delete
    std::array<double, dsp::kBands> gains{}; // Gains
    int band = 0;                            // Band
    double db = 0;
    bool on = false;                         // Visualizer
};

int takes(const std::string &option);        // 0 or 1 values; -1: not ours
bool parse(const std::string &option, const std::string &value, Action &action,
           std::string &error);
bool changes(const Action &action);          // needs the daemon to be running
bool run(const Action &action, Client &client, bool connected, std::string &error);

} // namespace cli
