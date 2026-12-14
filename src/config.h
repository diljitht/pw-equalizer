// SPDX-License-Identifier: GPL-3.0-or-later
// Settings and presets in JamesDSP's "key=value" .conf format.
#pragma once

#include "dsp.h"

#include <QString>
#include <QStringList>

namespace config {

QString dir();                               // ~/.config/pw-equalizer
QString presetDir();                         // ~/.config/pw-equalizer/presets
QString jamesdspDir();                       // ~/.config/jamesdsp

// Overlays the equalizer keys found in the file on top of params.
bool load(const QString &path, dsp::Params &params);
bool save(const QString &path, const dsp::Params &params);

// Own presets, then JamesDSP's presets with names not already taken.
QStringList userPresets();
QString presetPath(const QString &name);     // empty if there is no such file

} // namespace config
