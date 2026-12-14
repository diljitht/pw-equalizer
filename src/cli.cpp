// SPDX-License-Identifier: GPL-3.0-or-later
#include "cli.h"

#include "config.h"
#include "presets.h"

#include <charconv>
#include <cmath>
#include <cstdio>

#include <glib.h>

namespace cli {

static std::string number(double v)
{
    char buffer[32];
    const auto r = std::to_chars(buffer, buffer + sizeof(buffer), v);
    return std::string(buffer, r.ptr);
}

static bool toNumber(std::string s, double &value)
{
    if (s.starts_with('+'))
        s.erase(0, 1);
    const auto r = std::from_chars(s.data(), s.data() + s.size(), value);
    return r.ec == std::errc() && r.ptr == s.data() + s.size() && std::isfinite(value);
}

static bool toGain(const std::string &s, double &db, std::string &error)
{
    if (toNumber(s, db) && db >= -12 && db <= 12)
        return true;
    error = "'" + s + "' is not a gain from -12 to 12 dB";
    return false;
}

static bool toBand(std::string s, int &band, std::string &error)
{
    const std::string given = s;
    for (char &c : s)
        c = g_ascii_tolower(c);
    if (s.ends_with("hz"))
        s.resize(s.size() - 2);
    double scale = 1;
    if (s.ends_with('k')) {
        s.pop_back();
        scale = 1000;
    }
    double f = 0;
    if (toNumber(s, f))
        for (int i = 0; i < dsp::kBands; i++)
            if (std::fabs(dsp::kFreqs[i] - f * scale) < 0.5) {
                band = i;
                return true;
            }
    error = "there is no '" + given + "' band (see --help)";
    return false;
}

// Gains separated by commas, spaces or new lines; '#' starts a comment.
static bool toGains(const std::string &text, std::array<double, dsp::kBands> &gains,
                    std::string &error)
{
    std::vector<std::string> fields;
    std::string field;
    bool comment = false;
    for (const char c : text + "\n") {
        comment = c != '\n' && (comment || c == '#');
        if (!comment && !g_ascii_isspace(c) && c != ',' && c != ';') {
            field += c;
        } else if (!field.empty()) {
            fields.push_back(field);
            field.clear();
        }
    }
    if (fields.size() != dsp::kBands) {
        error = "expected 15 gains, got " + std::to_string(fields.size());
        return false;
    }
    for (int i = 0; i < dsp::kBands; i++)
        if (!toGain(fields[i], gains[i], error))
            return false;
    return true;
}

static bool readGains(const std::string &path, std::array<double, dsp::kBands> &gains,
                      std::string &error)
{
    char *contents = nullptr;
    gsize size = 0;
    if (!g_file_get_contents(path.c_str(), &contents, &size, nullptr)) {
        error = "cannot read " + path;
        return false;
    }
    const std::string text(contents, size);
    g_free(contents);
    if (text.find("tone_eq=") == std::string::npos)
        return toGains(text, gains, error);
    dsp::Params params;
    params.gains.fill(NAN);
    if (!config::load(path, params) || std::isnan(params.gains[0])) {
        error = "no equalizer settings in " + path;
        return false;
    }
    gains = params.gains;
    return true;
}

int takes(const std::string &option)
{
    for (const char *o : {"--status", "--list-presets", "--enable", "--disable", "--toggle"})
        if (option == o)
            return 0;
    for (const char *o : {"--preset", "--gains", "--file", "--band", "--zero", "--save", "--delete",
                          "--visualizer"})
        if (option == o)
            return 1;
    return -1;
}

bool parse(const std::string &option, const std::string &value, Action &a, std::string &error)
{
    a.name = value;
    if (option == "--status") a.kind = Action::Status;
    else if (option == "--list-presets") a.kind = Action::List;
    else if (option == "--enable") a.kind = Action::Enable;
    else if (option == "--disable") a.kind = Action::Disable;
    else if (option == "--toggle") a.kind = Action::Toggle;
    else if (option == "--preset") a.kind = Action::Preset;
    else if (option == "--save") a.kind = Action::Save;
    else if (option == "--delete") a.kind = Action::Delete;
    else if (option == "--visualizer") {
        a.kind = Action::Visualizer;
        a.on = value == "on";
        if (value != "on" && value != "off") {
            error = "--visualizer needs on or off";
            return false;
        }
    }
    else if (option == "--gains") {
        a.kind = Action::Gains;
        return toGains(value, a.gains, error);
    } else if (option == "--file") {
        a.kind = Action::Gains;
        return readGains(value, a.gains, error);
    } else if (option == "--zero") {
        a.kind = Action::Band;
        return toBand(value, a.band, error);
    } else if (option == "--band") {
        a.kind = Action::Band;
        const size_t eq = value.find('=');
        if (eq == std::string::npos) {
            error = "--band needs FREQ=DB, e.g. 1k=3";
            return false;
        }
        return toBand(value.substr(0, eq), a.band, error)
               && toGain(value.substr(eq + 1), a.db, error);
    }
    return true;
}

bool changes(const Action &action)
{
    return action.kind != Action::Status && action.kind != Action::List;
}

static void printStatus(const Client::State &s)
{
    std::printf("Equalizer:  %s\n", s.params.master ? "enabled" : "disabled");
    std::printf("Status:     %s\n", s.status.c_str());
    std::printf("Visualizer: %s\n", s.params.visualizer ? "on" : "off");
    std::printf("Preset:     %s\n", s.preset.empty() ? "Custom" : s.preset.c_str());
    std::string gains;
    for (int i = 0; i < dsp::kBands; i++)
        gains += (i ? "," : "") + number(s.params.gains[i]);
    std::printf("Gains:      %s\n\n", gains.c_str());
    for (int i = 0; i < dsp::kBands; i++)
        std::printf("  %5s Hz  %6s dB\n", number(dsp::kFreqs[i]).c_str(),
                    number(s.params.gains[i]).c_str());
}

bool run(const Action &a, Client &client, bool connected, std::string &error)
{
    switch (a.kind) {
    case Action::Status:
        if (!connected) {
            error = "not running";
            return false;
        }
        printStatus(client.state());
        return true;
    case Action::List:
        // works without the daemon
        for (const auto &p : kBuiltinPresets)
            std::puts(p.name);
        for (const std::string &name : config::userPresets())
            std::puts(name.c_str());
        return true;
    case Action::Enable:
    case Action::Disable:
        client.change([&](dsp::Params &p) { p.master = a.kind == Action::Enable; });
        break;
    case Action::Toggle:
        client.toggle();
        break;
    case Action::Visualizer:
        client.change([&](dsp::Params &p) { p.visualizer = a.on; });
        break;
    case Action::Preset:
        client.loadPreset(a.name);
        break;
    case Action::Gains:
        client.change([&](dsp::Params &p) { p.gains = a.gains; });
        break;
    case Action::Band:
        client.setGain(a.band, a.db);
        break;
    case Action::Save:
        client.savePreset(a.name);
        break;
    case Action::Delete:
        client.deletePreset(a.name);
        break;
    }
    error = client.wait();
    return error.empty();
}

} // namespace cli
