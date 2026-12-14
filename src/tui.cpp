// SPDX-License-Identifier: GPL-3.0-or-later
// The terminal interface, laid out like the window: curve, sliders, controls.
#include "tui.h"

#include "canvas.h"
#include "client.h"

#include <algorithm>
#include <charconv>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <curses.h>
#include <functional>
#include <glib-unix.h>
#include <unistd.h>

#undef timeout                               // curses macro

namespace {

namespace col = dracula;
using Style = Canvas::Style;

constexpr int kEscape = 27;
constexpr double kRange = 12;                // slider travel, dB
constexpr double kCurveRange = 15;           // as in the window
constexpr int kMinColumns = 80, kMinLines = 20;
const char *const kFilters[] = {"FIR minimum phase", "IIR 4th order", "IIR 6th order",
                                "IIR 8th order", "IIR 10th order", "IIR 12th order"};

using Text = std::u32string;

Text wide(const std::string &utf8)
{
    glong length = 0;
    gunichar *c = g_utf8_to_ucs4_fast(utf8.c_str(), -1, &length);
    Text text(reinterpret_cast<const char32_t *>(c), length);
    g_free(c);
    return text;
}

std::string narrow(const Text &text)
{
    char *utf8 = g_ucs4_to_utf8(reinterpret_cast<const gunichar *>(text.data()),
                                glong(text.size()), nullptr, nullptr, nullptr);
    const std::string result = utf8 ? utf8 : "";
    g_free(utf8);
    return result;
}

int length(const Text &text) { return int(text.size()); }

// Cut or padded to exactly `width` characters
Text fit(Text text, int width)
{
    text.resize(width, U' ');
    return text;
}

Text number(double v, int decimals)
{
    char buffer[32];
    const auto r = std::to_chars(buffer, buffer + sizeof(buffer), v,
                                 std::chars_format::fixed, decimals);
    return Text(buffer, r.ptr);
}

double tenth(double v) { return std::round(v * 10) / 10.0; }
Text decimal(double v) { return number(v, 1); }

Text frequency(int band)
{
    const double f = dsp::kFreqs[band];
    if (f < 1000)
        return number(f, 0);
    return number(f / 1000, std::fmod(f, 1000) == 0 ? 0 : 1) + U"k";
}

// What a click or the wheel did
enum class Press { Left, Right, WheelUp, WheelDown };

class Tui {
public:
    Tui(Client &client, GMainLoop *loop) : client(client), loop(loop) {}

    void draw(bool force = false);
    void key(int code, bool special);
    void mouse(const MEVENT &event);

private:
    enum class Mode { Main, Presets, Name, Delete };

    // Something on screen that reacts to the mouse
    struct Target {
        int y, x, height, width;
        std::function<void(Press, int, int)> act; // the press, row and column
    };
    // A widget in a row that is laid out left to right and wraps
    struct Item {
        Text text;
        Style style;
        std::function<void(Press)> act;      // none: plain text
        int space = 1;                       // columns before it
        bool newLine = false;
    };

    void drawHeader();
    void drawCurve(int top, int height);
    void drawSliders(int top, int height);
    void drawPresetList();
    void drawDialog();
    void drawTooSmall();
    bool tooSmall() const { return COLS < kMinColumns || LINES < kMinLines; }
    std::vector<Item> controls();
    std::vector<Item> footer();
    int flow(const std::vector<Item> &items, int y, bool paint);
    int place(int y, int x, const Text &text, Style style,
              std::function<void(Press)> act = {});
    void box(int y, int x, int height, int width);
    std::function<void(Press)> press(int key, int backKey = 0);
    void setGain(int i, double db);
    void dragTo(int row);
    void mainKey(int code);
    void presetKey(int code);
    void nameKey(int code, bool special);
    void openPresets();
    void saveName();
    void confirmDelete(bool yes);
    void nudge(double dsp::Params::*field, double value, double step, double lo, double hi);

    Client &client;
    GMainLoop *loop;
    Canvas canvas;
    Mode mode = Mode::Main;
    int band = 0;
    int entry = 0;                           // in the preset list
    int presetColumn = 0;                    // where the list drops down
    Text name;                            // being typed, or to delete
    std::vector<Target> targets;             // rebuilt by every draw()
    int dragging = -1;                       // band whose slider is held
    int sliderTop = 0, sliderHeight = 1;

public:
    std::string message;
};

// ---------------------------------------------------------------- building blocks

// Draws a widget and returns the column after it.
int Tui::place(int y, int x, const Text &text, Style style, std::function<void(Press)> act)
{
    canvas.put(y, x, text, style);
    if (act)
        targets.push_back({y, x, 1, length(text),
                           [act](Press p, int, int) { act(p); }});
    return x + text.size();
}

// Returns the number of lines used.
int Tui::flow(const std::vector<Item> &items, int y, bool paint)
{
    int line = 0, x = 1;
    for (const Item &item : items) {
        const int width = length(item.text);
        int space = x > 1 ? item.space : 0;
        if (x > 1 && (item.newLine || x + space + width > canvas.width())) {
            line++;
            x = 1;
            space = 0;
        }
        x += space;
        if (paint)
            place(y + line, x, item.text, item.style, item.act);
        x += width;
    }
    return line + 1;
}

void Tui::box(int y, int x, int height, int width)
{
    const Style edge{col::purple, col::current};
    canvas.fill(y, x, height, width, edge);
    const Text line(width - 2, U'─');
    canvas.put(y, x, U'╭' + line + U'╮', edge);
    canvas.put(y + height - 1, x, U'╰' + line + U'╯', edge);
    for (int row = y + 1; row < y + height - 1; row++) {
        canvas.put(row, x, U"│", edge);
        canvas.put(row, x + width - 1, U"│", edge);
    }
}

// A click that does what a key does, only while no dialog is in the way
std::function<void(Press)> Tui::press(int key, int backKey)
{
    return [this, key, backKey](Press p) {
        if (mode != Mode::Main)
            return;
        if (p == Press::Left)
            mainKey(key);
        else if (p == Press::Right && backKey)
            mainKey(backKey);
    };
}

// ---------------------------------------------------------------- the screen

void Tui::draw(bool force)
{
    canvas.resize(COLS, LINES);
    targets.clear();
    if (tooSmall()) {
        drawTooSmall();
        canvas.present(force);
        return;
    }
    drawHeader();

    // From the bottom: status bar and controls take what they need ...
    const auto bottom = footer();
    const auto options = controls();
    const int footerHeight = flow(bottom, 0, false);
    const int optionsHeight = flow(options, 0, false);
    const int footerTop = LINES - footerHeight;
    const int optionsTop = footerTop - optionsHeight;
    canvas.fill(footerTop, 0, footerHeight, COLS, {col::foreground, col::current});
    flow(bottom, footerTop, true);
    flow(options, optionsTop, true);

    // ... the curve and the sliders share the rest.
    const int top = 2;
    const int room = optionsTop - top - 1;
    // an odd height keeps the grid lines evenly spaced
    const int curve = (std::clamp((room - 3) * 2 / 5, 5, 11) - 1) | 1;
    drawCurve(top, curve);
    const int slidersTop = top + curve + (LINES >= 22 ? 1 : 0);
    drawSliders(slidersTop, top + room - slidersTop);

    if (mode == Mode::Presets)
        drawPresetList();
    else if (mode != Mode::Main)
        drawDialog();
    canvas.present(force);
}

void Tui::drawTooSmall()
{
    struct Line { Text text; Style style; };
    const Line lines[] = {
        {U"Terminal too small", {col::orange, col::background, true}},
        {U"Please make it bigger.", {col::foreground}},
        {U"Now " + number(COLS, 0) + U"×" + number(LINES, 0) + U", needs "
             + number(kMinColumns, 0) + U"×" + number(kMinLines, 0), {col::comment}},
    };
    int y = std::max(0, LINES / 2 - 2);
    auto centred = [](const Text &text) { return std::max(0, (COLS - length(text)) / 2); };
    for (const Line &line : lines)
        canvas.put(y++, centred(line.text), line.text, line.style);
    place(y + 1, centred(U"[q Close]"), U"[q Close]", {col::yellow},
          [this](Press p) { if (p == Press::Left) g_main_loop_quit(loop); });
}

void Tui::drawHeader()
{
    const Client::State &s = client.state();
    const bool on = s.params.master;
    auto toggle = press(' ');
    int x = place(0, 1, on ? U"[✓]" : U"[ ]",
                  {on ? col::green : col::red, col::background, true}, toggle);
    place(0, x, on ? U" Enabled" : U" Bypassed", {on ? col::foreground : col::red}, toggle);

    const Client::Preset *selected = client.preset(s.preset);
    const bool own = selected && selected->own;
    const Text current = s.preset.empty() ? Text(U"Custom") : wide(s.preset);
    const int room = std::clamp(COLS - 52, 8, 18);
    const Text combo = U" " + fit(current, room) + U" ▾ ";
    const int width = 7 + length(combo) + 1 + 11 + 1 + 7;
    x = place(0, COLS - width - 1, U"Preset ", {col::comment});
    presetColumn = x;
    x = place(0, x, combo, {col::foreground, col::current}, [this](Press p) {
        if (p != Press::Left)
            return;
        if (mode == Mode::Presets)
            mode = Mode::Main;
        else if (mode == Mode::Main)
            openPresets();
    });
    x = place(0, x + 1, U"[s Save as]", {col::cyan}, press('s'));
    place(0, x + 1, U"[x Del]", {own ? col::red : col::comment}, press('x'));
}

// The requested frequency response, drawn with braille dots on a log scale
void Tui::drawCurve(int top, int height)
{
    const dsp::Params &p = client.state().params;
    const int left = 5, width = COLS - left - 1;
    if (width < 10)
        return;
    auto rowOf = [&](double db) {
        return int(std::lround((kCurveRange - db) / (2 * kCurveRange) * (height - 1)));
    };
    const int step = height >= 11 ? 6 : 12;
    for (int db = -12; db <= 12; db += step) {
        const Text label = number(db, 0);
        canvas.put(top + rowOf(db), 4 - length(label), label, {col::comment});
        canvas.put(top + rowOf(db), left, Text(width, U'─'), {col::current});
    }

    const dsp::Curve curve(p.gains, p.interpolation);
    const int dotsX = width * 2, dotsY = height * 4;
    std::vector<uint8_t> cells(size_t(width) * height, 0);
    const int bits[2][4] = {{0x01, 0x02, 0x04, 0x40}, {0x08, 0x10, 0x20, 0x80}};
    int previous = -1;
    for (int x = 0; x < dotsX; x++) {
        const double f = 20 * std::pow(1000.0, x / double(dotsX - 1)); // 20 Hz .. 20 kHz
        const double db = std::clamp(p.eq ? curve.at(f) : 0.0, -kCurveRange, kCurveRange);
        const int y = int(std::lround((kCurveRange - db) / (2 * kCurveRange) * (dotsY - 1)));
        const int from = previous < 0 ? y : previous;
        // join with the previous column so steep parts stay a line
        for (int d = std::min(from, y); d <= std::max(from, y); d++)
            if (d != from || d == y)
                cells[size_t(d / 4) * width + x / 2] |= bits[x % 2][d % 4];
        previous = y;
    }
    const unsigned colour = p.master && p.eq ? col::purple : col::comment;
    for (int row = 0; row < height; row++)
        for (int c = 0; c < width; c++)
            if (const int v = cells[size_t(row) * width + c])
                canvas.put(top + row, left + c, Text(1, char32_t(0x2800 + v)), {colour});
}

void Tui::drawSliders(int top, int height)
{
    const dsp::Params &p = client.state().params;
    const bool on = p.master && p.eq;
    const int column = std::clamp((COLS - 5) / dsp::kBands, 5, 7);
    const int left = (COLS - dsp::kBands * column) / 2 + 2;
    sliderTop = top + 1;                     // values above, frequencies below
    sliderHeight = std::max(3, height - 2);

    for (int i = 0; i < dsp::kBands; i++) {
        const int x = left + i * column, mid = x + column / 2;
        const bool selected = i == band;
        const Style label{selected ? col::pink : col::foreground, col::background, selected};
        auto centred = [&](const Text &text) { return mid - length(text) / 2; };
        Text value = decimal(p.gains[i]);
        if (value.size() > 4)                // "-12.0" would run into its neighbour
            value = number(p.gains[i], 0);
        canvas.put(top, std::min(centred(value), x + column - length(value)), value, label);
        canvas.put(sliderTop + sliderHeight, centred(frequency(i)), frequency(i),
                   {selected ? col::pink : col::comment, col::background, selected});

        const int knob = int(std::lround((kRange - std::clamp(p.gains[i], -kRange, kRange))
                                         / (2 * kRange) * (sliderHeight - 1)));
        for (int row = 0; row < sliderHeight; row++) {
            if (row == knob) {
                canvas.put(sliderTop + row, mid - 1, U"▐█▌",
                           {selected ? col::pink : col::foreground});
            } else {
                // filled from the bottom up to the handle, as in the window
                const bool filled = row > knob;
                canvas.put(sliderTop + row, mid, filled ? U"┃" : U"│",
                           {filled ? (on ? col::purple : col::comment) : col::current});
            }
        }
        targets.push_back({top, x, height, column, [this, i](Press pr, int row, int) {
            if (mode != Mode::Main)
                return;
            band = i;
            if (pr == Press::WheelUp || pr == Press::WheelDown)
                setGain(i, client.state().params.gains[i] + (pr == Press::WheelUp ? 0.5 : -0.5));
            else if (pr == Press::Left && row >= sliderTop && row < sliderTop + sliderHeight) {
                dragging = i;
                dragTo(row);
            }
        }});
    }
}

// Equalizer, filter and limiter settings, below the sliders
std::vector<Tui::Item> Tui::controls()
{
    const dsp::Params p = client.state().params;
    const Style box{col::foreground, col::current}, text{col::comment};
    std::vector<Item> items;
    items.push_back({p.eq ? U"[✓]" : U"[ ]", {p.eq ? col::green : col::red}, press('e')});
    items.push_back({U"e Equalizer", {col::foreground}, press('e')});
    items.push_back({U" f " + wide(kFilters[p.filterType]) + U" ▾ ", box, press('f', 'F'), 2});
    items.push_back({p.interpolation ? U" i Akima ▾ " : U" i PCHIP ▾ ",
                     p.filterType ? Style{col::comment, col::current} : box, press('i')});

    // a spin box: "-" and "+" around the value, which also takes the wheel
    auto spin = [&](const Text &label, const Text &value, int down, int up,
                    bool newLine = false) {
        auto wheel = [this, down, up](Press pr) {
            if (mode != Mode::Main)
                return;
            if (pr == Press::WheelUp)
                mainKey(up);
            else if (pr == Press::WheelDown)
                mainKey(down);
        };
        if (!label.empty())
            items.push_back({label, text, wheel, 2, newLine});
        const Style button{col::cyan, col::current, true};
        items.push_back({U" - ", button, press(down)});
        items.push_back({value, box, wheel, 0});
        items.push_back({U" + ", button, press(up), 0});
    };
    spin(U"Post gain", decimal(p.postGain) + U" dB", 'g', 'G', true);
    spin(U"Limiter", decimal(std::min(p.limThreshold, -0.1)) + U" dB", 't', 'T');
    spin(U"", number(p.limRelease, 0) + U" ms", 'r', 'R');
    return items;
}

// The status bar, with the actions that have no widget of their own
std::vector<Tui::Item> Tui::footer()
{
    const Style key{col::yellow, col::current};
    std::vector<Item> items;
    // Errors and messages take the status's place, never the buttons'.
    const std::string &status = client.state().status;
    const bool warning = status.starts_with("Error") || status.starts_with("JamesDSP");
    const bool quiet = message.empty() && !warning;
    Text shown = wide(message.empty() ? status : message);
    if (length(shown) > COLS - 2)
        shown.resize(COLS - 2);
    items.push_back({shown, {quiet ? col::green : col::orange, col::current, !quiet}, {}});
    items.push_back({U"[0 Zero band]", key, press('0'), 3});
    items.push_back({U"[q Close]", key, press('q')});
    items.push_back({U"[Q Stop]", {col::red, col::current}, press('Q')});
    items.push_back({U"←→ band  ↑↓ gain", {col::comment, col::current}, {}, 2});
    return items;
}

void Tui::drawPresetList()
{
    const auto &list = client.state().presets;
    const int width = 30;
    const int count = int(list.size());
    const int rows = std::clamp(LINES - 5, 1, std::max(1, count));
    const int x = std::clamp(presetColumn, 0, COLS - width);
    const int y = 1;
    const int first = std::clamp(entry - rows + 1, 0, std::max(0, count - rows));
    targets.clear();                         // nothing below the list reacts
    drawHeader();
    box(y, x, rows + 3, width);
    for (int row = 0; row < rows && first + row < count; row++) {
        const int i = first + row;
        const bool here = i == entry;
        const Text text = fit(U" " + wide(list[i].name) + (list[i].user ? U"  (yours)" : U""),
                              width - 2);
        place(y + 1 + row, x + 1, text,
              {here ? col::background : col::foreground, here ? col::purple : col::current, here},
              [this, i](Press p) {
                  if (p == Press::Left) {
                      entry = i;
                      presetKey('\n');
                  }
              });
    }
    place(y + rows + 1, x + 2, U"[Esc Back]", {col::cyan, col::current},
          [this](Press p) { if (p == Press::Left) mode = Mode::Main; });
    if (first > 0)
        canvas.put(y, x + width - 4, U"▲", {col::purple, col::current});
    if (first + rows < count)
        canvas.put(y + rows + 2, x + width - 4, U"▼", {col::purple, col::current});
}

void Tui::drawDialog()
{
    const int width = std::min(46, COLS), height = 7;
    const int x = (COLS - width) / 2, y = std::max(0, (LINES - height) / 2);
    const Style text{col::foreground, col::current}, button{col::cyan, col::current, true};
    targets.clear();
    box(y, x, height, width);
    if (mode == Mode::Name) {
        canvas.put(y + 1, x + 2, U"Save preset", {col::purple, col::current, true});
        canvas.put(y + 2, x + 2, U"Preset name", text);
        const int room = width - 6;
        const Text tail = length(name) > room - 1 ? name.substr(name.size() - (room - 1)) : name;
        canvas.put(y + 3, x + 2, fit(U" " + tail + U"▏", room + 2),
                   {col::foreground, col::background});
        int at = place(y + 5, x + 2, U"[Enter Save]", button,
                       [this](Press p) { if (p == Press::Left) saveName(); });
        place(y + 5, at + 2, U"[Esc Cancel]", button,
              [this](Press p) { if (p == Press::Left) mode = Mode::Main; });
    } else {
        canvas.put(y + 1, x + 2, U"Delete preset", {col::purple, col::current, true});
        canvas.put(y + 3, x + 2, fit(U"Delete \"" + name + U"\"?", width - 4), text);
        int at = place(y + 5, x + 2, U"[y Yes]", {col::red, col::current, true},
                       [this](Press p) { if (p == Press::Left) confirmDelete(true); });
        place(y + 5, at + 2, U"[n No]", button,
              [this](Press p) { if (p == Press::Left) confirmDelete(false); });
    }
}

// ---------------------------------------------------------------- input

void Tui::setGain(int i, double db)
{
    client.setGain(i, std::clamp(tenth(db), -kRange, kRange));
}

void Tui::dragTo(int row)
{
    const double at = std::clamp(row - sliderTop, 0, sliderHeight - 1);
    setGain(dragging, kRange - at / (sliderHeight - 1) * 2 * kRange);
}

void Tui::mouse(const MEVENT &e)
{
    Press press;
    if (e.bstate & BUTTON4_PRESSED) {
        press = Press::WheelUp;
    } else if (e.bstate & BUTTON5_PRESSED) {
        press = Press::WheelDown;
    } else if (e.bstate & BUTTON1_PRESSED) {
        press = Press::Left;
    } else if (e.bstate & BUTTON3_PRESSED) {
        press = Press::Right;
    } else {
        if (e.bstate & BUTTON1_RELEASED)
            dragging = -1;
        else if (dragging >= 0 && (e.bstate & REPORT_MOUSE_POSITION))
            dragTo(e.y);
        return;
    }
    // Some terminals report motion with the button held as another press.
    if (press == Press::Left && dragging >= 0) {
        dragTo(e.y);
        return;
    }
    message.clear();
    if (mode == Mode::Presets && !tooSmall() && (press == Press::WheelUp || press == Press::WheelDown)) {
        presetKey(press == Press::WheelUp ? KEY_UP : KEY_DOWN);
        return;
    }
    // Later targets are drawn on top of earlier ones.
    for (auto t = targets.rbegin(); t != targets.rend(); ++t) {
        if (e.y >= t->y && e.y < t->y + t->height && e.x >= t->x && e.x < t->x + t->width) {
            const auto act = t->act;         // acting may redraw the screen
            act(press, e.y, e.x);
            return;
        }
    }
}

void Tui::key(int code, bool special)
{
    message.clear();
    dragging = -1;
    if (tooSmall()) {                        // nothing to edit that can be seen
        if (code == 'q' || code == kEscape)
            g_main_loop_quit(loop);
        return;
    }
    switch (mode) {
    case Mode::Main:
        mainKey(code);
        break;
    case Mode::Presets:
        presetKey(code);
        break;
    case Mode::Name:
        nameKey(code, special);
        break;
    case Mode::Delete:
        confirmDelete(code == 'y' || code == 'Y');
        break;
    }
}

void Tui::openPresets()
{
    mode = Mode::Presets;
    entry = 0;
    const auto &list = client.state().presets;
    for (int i = 0; i < int(list.size()); i++)
        if (list[i].name == client.state().preset)
            entry = i;
}

void Tui::confirmDelete(bool yes)
{
    if (yes)
        client.deletePreset(narrow(name));
    mode = Mode::Main;
}

void Tui::saveName()
{
    const size_t a = name.find_first_not_of(U' '), b = name.find_last_not_of(U' ');
    if (a != Text::npos)
        client.savePreset(narrow(name.substr(a, b - a + 1)));
    mode = Mode::Main;
}

void Tui::nudge(double dsp::Params::*field, double value, double step, double lo, double hi)
{
    client.change([&](dsp::Params &p) { p.*field = std::clamp(tenth(value + step), lo, hi); });
}

void Tui::mainKey(int code)
{
    const dsp::Params p = client.state().params;
    switch (code) {
    case KEY_LEFT: case 'h': band = std::max(0, band - 1); break;
    case KEY_RIGHT: case 'l': band = std::min(dsp::kBands - 1, band + 1); break;
    case KEY_HOME: band = 0; break;
    case KEY_END: band = dsp::kBands - 1; break;
    case KEY_UP: case 'k': setGain(band, p.gains[band] + 0.1); break;
    case KEY_DOWN: case 'j': setGain(band, p.gains[band] - 0.1); break;
    case KEY_PPAGE: case 'K': setGain(band, p.gains[band] + 1); break;
    case KEY_NPAGE: case 'J': setGain(band, p.gains[band] - 1); break;
    case '0': setGain(band, 0); break;
    case ' ': client.toggle(); break;
    case 'e': client.change([](dsp::Params &s) { s.eq = !s.eq; }); break;
    case 'f': client.change([](dsp::Params &s) { s.filterType = (s.filterType + 1) % 6; }); break;
    case 'F': client.change([](dsp::Params &s) { s.filterType = (s.filterType + 5) % 6; }); break;
    case 'i': client.change([](dsp::Params &s) { s.interpolation = 1 - s.interpolation; }); break;
    case 'g': nudge(&dsp::Params::postGain, p.postGain, -0.5, -15, 15); break;
    case 'G': nudge(&dsp::Params::postGain, p.postGain, 0.5, -15, 15); break;
    case 't': nudge(&dsp::Params::limThreshold, std::min(p.limThreshold, -0.1), -0.5, -60, -0.1); break;
    case 'T': nudge(&dsp::Params::limThreshold, std::min(p.limThreshold, -0.1), 0.5, -60, -0.1); break;
    case 'r': nudge(&dsp::Params::limRelease, p.limRelease, -5, 1.5, 500); break;
    case 'R': nudge(&dsp::Params::limRelease, p.limRelease, 5, 1.5, 500); break;
    case 'p': openPresets(); break;
    case 's':
        mode = Mode::Name;
        name.clear();
        break;
    case 'x': {
        const Client::Preset *selected = client.preset(client.state().preset);
        if (selected && selected->own) {
            name = wide(selected->name);
            mode = Mode::Delete;
        } else {
            message = "Load one of your saved presets first; built-in ones stay.";
        }
        break;
    }
    case 'q': case kEscape: g_main_loop_quit(loop); break;
    case 'Q': client.quitDaemon(); g_main_loop_quit(loop); break;
    }
}

void Tui::presetKey(int code)
{
    const auto &list = client.state().presets;
    const int last = std::max(0, int(list.size()) - 1);
    switch (code) {
    case KEY_UP: case 'k': entry = std::max(0, entry - 1); break;
    case KEY_DOWN: case 'j': entry = std::min(last, entry + 1); break;
    case KEY_HOME: entry = 0; break;
    case KEY_END: entry = last; break;
    case KEY_PPAGE: entry = std::max(0, entry - 10); break;
    case KEY_NPAGE: entry = std::min(last, entry + 10); break;
    case '\n': case '\r': case KEY_ENTER:
        if (entry < int(list.size()))
            client.loadPreset(list[entry].name);
        mode = Mode::Main;
        break;
    case 'q': case 'p': case kEscape: mode = Mode::Main; break;
    }
}

void Tui::nameKey(int code, bool special)
{
    if (code == kEscape) {
        mode = Mode::Main;
    } else if (code == '\n' || code == '\r' || (special && code == KEY_ENTER)) {
        saveName();
    } else if ((special && code == KEY_BACKSPACE) || code == 127 || code == 8) {
        if (!name.empty())
            name.pop_back();
    } else if (!special && code >= 32) {
        name += char32_t(code);
    }
}

} // namespace

int runTui(Client &client)
{
    std::setlocale(LC_ALL, "");
    if (!initscr()) {
        std::fputs("pw-equalizer: cannot use this terminal\n", stderr);
        return 1;
    }
    cbreak();
    noecho();
    set_escdelay(25);
    curs_set(0);
    refresh();
    // ncurses only reads the input; Canvas draws. Reading through a window of
    // its own keeps ncurses from repainting the screen.
    WINDOW *keys = newwin(1, 1, 0, 0);
    keypad(keys, TRUE);
    nodelay(keys, TRUE);
    wrefresh(keys);

    // Report presses at once, and movement while a button is held (for dragging).
    mousemask(BUTTON1_PRESSED | BUTTON1_RELEASED | BUTTON3_PRESSED | BUTTON4_PRESSED
                  | BUTTON5_PRESSED | REPORT_MOUSE_POSITION,
              nullptr);
    mouseinterval(0);
    std::fputs("\033[?1002h", stdout);
    std::fflush(stdout);

    GMainLoop *loop = g_main_loop_new(nullptr, FALSE);
    bool lost = false;
    Tui tui(client, loop);
    // Handles one pending key or mouse event, if there is one.
    std::function<bool()> handle = [&] {
        wint_t c;
        const int kind = wget_wch(keys, &c);
        if (kind == ERR)
            return false;
        MEVENT event;
        if (kind == KEY_CODE_YES && c == KEY_MOUSE) {
            if (getmouse(&event) == OK) {
                tui.mouse(event);
                tui.draw();                  // the next event must see fresh targets
            }
        } else if (kind == KEY_CODE_YES && c == KEY_RESIZE) {
            wrefresh(keys);                  // let ncurses clear first
            tui.draw(true);
        } else {
            tui.key(int(c), kind == KEY_CODE_YES);
            tui.draw();
        }
        return true;
    };
    const guint inputSource = g_unix_fd_add(
        STDIN_FILENO, G_IO_IN,
        [](int, GIOCondition, gpointer data) -> gboolean {
            while ((*static_cast<std::function<bool()> *>(data))()) {
            }
            return G_SOURCE_CONTINUE;
        },
        &handle);
    // A resize does not make stdin readable, so also look now and then.
    const guint timerSource = g_timeout_add(
        100,
        [](gpointer data) -> gboolean {
            while ((*static_cast<std::function<bool()> *>(data))()) {
            }
            return G_SOURCE_CONTINUE;
        },
        &handle);
    client.onUpdate = [&] { tui.draw(); };
    client.onError = [&](const std::string &m) {
        tui.message = m;
        tui.draw();
    };
    client.onLost = [&] {
        lost = true;
        g_main_loop_quit(loop);
    };

    tui.draw(true);
    g_main_loop_run(loop);
    client.onUpdate = nullptr;
    client.onError = nullptr;
    client.onLost = nullptr;
    g_source_remove(inputSource);
    g_source_remove(timerSource);
    g_main_loop_unref(loop);
    std::fputs("\033[?1002l\033[0m", stdout);
    std::fflush(stdout);
    delwin(keys);
    endwin();
    if (lost)
        std::puts("The equalizer was stopped.");
    return 0;
}
