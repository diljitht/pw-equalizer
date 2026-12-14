// SPDX-License-Identifier: GPL-3.0-or-later
// The window: the same layout, colours, keys and mouse actions as the terminal
// interface.
#pragma once

#include "client.h"

#include <gtk/gtk.h>

class Window {
public:
    explicit Window(Client &client);
    ~Window();
    Window(const Window &) = delete;

    void present();
    void refresh();                          // client state -> widgets
    void spectrum();                         // new visualiser levels
    void showError(const std::string &message);

    GtkWidget *widget = nullptr;             // the toplevel

private:
    void build();
    void fitUnits(int width);                 // dB and Hz, where there is room
    void select(int band);
    void setGain(int band, double db);
    void openPresets();
    void savePreset();
    void deletePreset();
    void showShortcuts();
    bool confirm(const std::string &title, const std::string &question);
    bool key(const GdkEventKey &event);
    void drawCurve(cairo_t *cr);

    Client &client;
    bool updating = false;
    bool units = false;                      // written after the numbers
    guint unitsSource = 0;                   // a refresh waiting for that
    int band = 0;                            // selected
    double scrolled = 0;                     // touchpad scrolling not yet used
    std::string message;                     // shown in the bottom bar
    std::vector<std::string> listed;         // presets in the menu

    GtkWidget *curve = nullptr, *enabled = nullptr, *notice = nullptr;
    GtkWidget *presetButton = nullptr, *presetLabel = nullptr, *presetMenu = nullptr;
    GtkWidget *removeButton = nullptr;
    GtkWidget *visualizer = nullptr;
    GtkWidget *sliders[dsp::kBands] = {};
    GtkWidget *values[dsp::kBands] = {};
    GtkWidget *frequencies[dsp::kBands] = {};
    bool held[dsp::kBands] = {};             // slider being dragged
};
