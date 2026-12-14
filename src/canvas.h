// SPDX-License-Identifier: GPL-3.0-or-later
// A screen of coloured cells, written to the terminal as 24-bit colour.
#pragma once

#include <string>
#include <vector>

// https://draculatheme.com/contribute
namespace dracula {
constexpr unsigned background = 0x282a36, current = 0x44475a, foreground = 0xf8f8f2,
                   comment = 0x6272a4, cyan = 0x8be9fd, green = 0x50fa7b, orange = 0xffb86c,
                   pink = 0xff79c6, purple = 0xbd93f9, red = 0xff5555, yellow = 0xf1fa8c;

// The visualizer: green, turning yellow and then red towards the tip of a bar
constexpr float kYellowAbove = 0.4f, kRedAbove = 0.65f;  // of a bar's full length
constexpr unsigned levelColour(float level)
{
    return level > kRedAbove ? red : level > kYellowAbove ? yellow : green;
}
}

class Canvas {
public:
    struct Style {
        unsigned fg = dracula::foreground;
        unsigned bg = dracula::background;
        bool bold = false;
    };

    void resize(int width, int height);      // also clears
    int width() const { return w; }
    int height() const { return h; }

    // Text outside the canvas is cut off.
    void put(int y, int x, const std::u32string &text, Style style);
    void fill(int y, int x, int height, int width, Style style);

    // Writes the frame to the terminal, unless it is the one already there.
    void present(bool force = false);

private:
    struct Cell {
        char32_t c = U' ';                   // 0: right half of a wide character
        Style style;
    };

    int w = 0, h = 0;
    std::vector<Cell> cells;
    std::vector<std::string> last;           // as written, line by line
};
