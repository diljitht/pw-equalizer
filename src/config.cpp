// SPDX-License-Identifier: GPL-3.0-or-later
#include "config.h"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <fstream>

#include <glib.h>

namespace fs = std::filesystem;

namespace config {

std::string dir() { return std::string(g_get_user_config_dir()) + "/pw-equalizer"; }
std::string presetDir() { return dir() + "/presets"; }
std::string jamesdspDir() { return std::string(g_get_user_config_dir()) + "/jamesdsp"; }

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

        double n = 0;
        const bool ok = parse(value, n);
        if (key == "master_enable") p.master = value == "true";
        else if (key == "tone_enable") p.eq = value == "true";
        else if (key == "tone_filtertype" && ok) p.filterType = int(std::clamp(n, 0.0, 5.0));
        else if (key == "tone_interpolation" && ok) p.interpolation = int(std::clamp(n, 0.0, 1.0));
        else if (key == "master_limthreshold" && ok) p.limThreshold = n;
        else if (key == "master_limrelease" && ok) p.limRelease = n;
        else if (key == "master_postgain" && ok) p.postGain = n;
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
                all = parse(fields[dsp::kBands + i], gains[i]);
            if (!all)
                continue;
            p.gains = gains;
        } else {
            continue;
        }
        found = true;
    }
    return found;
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
                             + "\nmaster_limrelease=" + format(p.limRelease)
                             + "\nmaster_limthreshold=" + format(p.limThreshold)
                             + "\nmaster_postgain=" + format(p.postGain)
                             + "\ntone_enable=" + flag(p.eq)
                             + "\ntone_eq=" + eq
                             + "\ntone_filtertype=" + std::to_string(p.filterType)
                             + "\ntone_interpolation=" + std::to_string(p.interpolation) + "\n";
    // replaces the file in one step
    return g_file_set_contents(path.c_str(), text.data(), gssize(text.size()), nullptr);
}

static std::vector<std::string> presetDirs()
{
    return {presetDir(), jamesdspDir() + "/presets"};
}

std::vector<std::string> userPresets()
{
    std::vector<std::string> names;
    for (const std::string &d : presetDirs()) {
        std::vector<std::string> here;
        std::error_code error;
        for (const auto &entry : fs::directory_iterator(d, error))
            if (entry.path().extension() == ".conf" && entry.is_regular_file(error))
                here.push_back(entry.path().stem());
        std::sort(here.begin(), here.end());
        for (const std::string &name : here)
            if (std::find(names.begin(), names.end(), name) == names.end())
                names.push_back(name);
    }
    return names;
}

std::string presetPath(const std::string &name)
{
    for (const std::string &d : presetDirs()) {
        const std::string path = d + "/" + name + ".conf";
        std::error_code error;
        if (fs::is_regular_file(path, error))
            return path;
    }
    return {};
}

} // namespace config
