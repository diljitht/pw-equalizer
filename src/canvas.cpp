// SPDX-License-Identifier: GPL-3.0-or-later
#include "canvas.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>

#include <glib.h>

namespace {

bool trueColour()
{
    const char *v = std::getenv("COLORTERM");
    return v && (std::strcmp(v, "truecolor") == 0 || std::strcmp(v, "24bit") == 0);
}

// Closest entry of the 256 colour palette, for terminals without 24-bit colour
int nearest256(unsigned rgb)
{
    const int r = rgb >> 16, g = (rgb >> 8) & 255, b = rgb & 255;
    const int levels[] = {0, 95, 135, 175, 215, 255};
    auto level = [&](int v) {
        int best = 0;
        for (int i = 1; i < 6; i++)
            if (std::abs(levels[i] - v) < std::abs(levels[best] - v))
                best = i;
        return best;
    };
    auto distance = [&](int cr, int cg, int cb) {
        return (r - cr) * (r - cr) + (g - cg) * (g - cg) + (b - cb) * (b - cb);
    };
    const int cr = level(r), cg = level(g), cb = level(b);
    const int grey = std::clamp(((r + g + b) / 3 - 3) / 10, 0, 23), v = 8 + 10 * grey;
    return distance(v, v, v) < distance(levels[cr], levels[cg], levels[cb])
               ? 232 + grey
               : 16 + 36 * cr + 6 * cg + cb;
}

std::string colour(bool background, unsigned rgb)
{
    static const bool direct = trueColour();
    std::string s = background ? "48;" : "38;";
    if (direct)
        return s + "2;" + std::to_string(rgb >> 16) + ';' + std::to_string((rgb >> 8) & 255)
               + ';' + std::to_string(rgb & 255);
    return s + "5;" + std::to_string(nearest256(rgb));
}

} // namespace

void Canvas::resize(int width, int height)
{
    w = width;
    h = height;
    cells.assign(size_t(w) * h, Cell{});
}

void Canvas::put(int y, int x, const std::u32string &text, Style style)
{
    if (y < 0 || y >= h)
        return;
    for (const char32_t c : text) {
        const int cw = wcwidth(wchar_t(c));
        if (cw <= 0)
            continue;                        // control and combining characters
        if (x >= 0 && x + cw <= w) {
            cells[size_t(y) * w + x] = {c, style};
            if (cw == 2)
                cells[size_t(y) * w + x + 1] = {0, style};
        }
        x += cw;
    }
}

void Canvas::fill(int y, int x, int height, int width, Style style)
{
    for (int row = y; row < y + height; row++)
        put(row, x, std::u32string(std::max(0, width), U' '), style);
}

// Writes only the lines that changed: the visualiser redraws 30 times a second.
void Canvas::present(bool force)
{
    if (force || last.size() != size_t(h))
        last.assign(h, {});
    std::string changed;
    for (int y = 0; y < h; y++) {
        std::string out = "\033[" + std::to_string(y + 1) + ";1H";
        Style active;
        bool first = true;
        for (int x = 0; x < w; x++) {
            const Cell &cell = cells[size_t(y) * w + x];
            if (!cell.c)
                continue;
            const Style &s = cell.style;
            if (first || s.fg != active.fg || s.bg != active.bg || s.bold != active.bold) {
                out += std::string("\033[0;") + (s.bold ? "1;" : "") + colour(false, s.fg)
                       + ';' + colour(true, s.bg) + 'm';
                active = s;
                first = false;
            }
            char utf8[6];
            out.append(utf8, g_unichar_to_utf8(cell.c, utf8));
        }
        if (out != last[y]) {
            changed += out;
            last[y] = std::move(out);
        }
    }
    if (changed.empty())
        return;
    // "synchronized update": terminals that know it swap the frame in one go
    const std::string frame = "\033[?2026h" + changed + "\033[0m\033[?2026l";
    std::fwrite(frame.data(), 1, frame.size(), stdout);
    std::fflush(stdout);
}
