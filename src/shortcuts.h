// SPDX-License-Identifier: GPL-3.0-or-later
// The keys both the window and the terminal interface understand, as listed in
// their shortcuts pop-up.
#pragma once

struct Shortcut {
    const char *keys, *action;
};

constexpr Shortcut kShortcuts[] = {
    {"← →  h l", "Select a band"},
    {"Home  End", "First, last band"},
    {"↑ ↓  k j", "Gain by 0.1 dB"},
    {"PgUp PgDn  K J", "Gain by 1 dB"},
    {"Mouse wheel", "Gain by 0.5 dB"},
    {"0", "Set the band to 0 dB"},
    {"Space", "Enable or disable"},
    {"p", "Presets"},
    {"s", "Save as a preset"},
    {"x", "Delete your preset"},
    {"v", "Visualizer on or off"},
    {"?", "Shortcuts"},
    {"q  Esc", "Close"},
};
