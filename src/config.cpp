// SPDX-License-Identifier: GPL-3.0-or-later
#include "config.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>

#include <glib.h>

namespace fs = std::filesystem;

namespace config {

std::string dir() { return std::string(g_get_user_config_dir()) + "/pw-equalizer"; }
std::string presetDir() { return dir() + "/presets"; }

static std::string trim(const std::string &s)
{
    const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

// Locale independent: GTK switches the C locale to the user's.
static bool parse(const std::string &s, double &value)
{
    double v = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc() || r.ptr != s.data() + s.size())
        return false;
    value = v;
    return true;
}

static std::string format(double v)
{
    char buffer[32];
    const auto r = std::to_chars(buffer, buffer + sizeof(buffer), v,
                                 std::chars_format::general, 6);
    return std::string(buffer, r.ptr);
}

bool load(const std::string &path, dsp::Params &p)
{
    std::ifstream file(path);
    if (!file)
        return false;

    bool found = false;
    for (std::string line; std::getline(file, line);) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        const std::string key = trim(line.substr(0, eq));
        std::string value = trim(line.substr(eq + 1));
        if (value.size() > 1 && value.front() == '"' && value.back() == '"')
            value = value.substr(1, value.size() - 2);

        if (key == "master_enable") p.master = value == "true";
        else if (key == "visualizer") p.visualizer = value == "true";
        else if (key == "tone_eq") {
            // 15 frequencies followed by 15 gains
            std::vector<std::string> fields;
            for (size_t at = 0;;) {
                const size_t next = value.find(';', at);
                fields.push_back(trim(value.substr(at, next - at)));
                if (next == std::string::npos)
                    break;
                at = next + 1;
            }
            if (fields.size() != 2 * dsp::kBands)
                continue;
            std::array<double, dsp::kBands> gains{};
            bool all = true;
            for (int i = 0; i < dsp::kBands && all; i++)
                all = parse(fields[dsp::kBands + i], gains[i]) && std::isfinite(gains[i]);
            if (!all)
                continue;
            for (double &g : gains)          // the range of the sliders
                g = std::clamp(g, -12.0, 12.0);
            p.gains = gains;
        } else {
            continue;
        }
        found = true;
    }
    return found;
}

bool loadGains(const std::string &path, std::array<double, dsp::kBands> &gains)
{
    dsp::Params params;
    params.gains.fill(NAN);
    if (!load(path, params) || std::isnan(params.gains[0]))
        return false;
    gains = params.gains;
    return true;
}

bool save(const std::string &path, const dsp::Params &p)
{
    std::error_code error;
    fs::create_directories(fs::path(path).parent_path(), error);

    auto flag = [](bool v) { return std::string(v ? "true" : "false"); };
    std::string eq;
    for (double f : dsp::kFreqs)
        eq += format(f) + ".0;";
    for (double g : p.gains)
        eq += format(g) + ';';
    eq.pop_back();

    const std::string text = "master_enable=" + flag(p.master)
                             + "\nvisualizer=" + flag(p.visualizer)
                             + "\ntone_eq=" + eq + "\n";
    // replaces the file in one step
    return g_file_set_contents(path.c_str(), text.data(), gssize(text.size()), nullptr);
}

std::vector<std::string> userPresets()
{
    std::vector<std::string> names;
    std::error_code error;
    for (const auto &entry : fs::directory_iterator(presetDir(), error)) {
        const std::string name = entry.path().stem();
        // names go out as JSON and onto the screen, so they must be UTF-8
        if (entry.path().extension() == ".conf" && entry.is_regular_file(error)
            && g_utf8_validate(name.c_str(), -1, nullptr))
            names.push_back(name);
    }
    std::sort(names.begin(), names.end());
    return names;
}

std::string presetPath(const std::string &name)
{
    const std::string path = presetDir() + "/" + name + ".conf";
    std::error_code error;
    return fs::is_regular_file(path, error) ? path : std::string();
}

} // namespace config
