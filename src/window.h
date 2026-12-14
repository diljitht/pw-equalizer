// SPDX-License-Identifier: GPL-3.0-or-later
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
    void showError(const std::string &message);
    bool visible() const { return gtk_widget_get_visible(widget); }

    GtkWidget *widget = nullptr;             // the toplevel

private:
    void build();
    void sliderMoved(int band);
    void drawCurve(cairo_t *cr);
    void savePreset();
    void deletePreset();
    bool confirm(const std::string &question);

    Client &client;
    bool updating = false;
    std::vector<std::string> listed;         // presets in the combo box

    GtkWidget *curve = nullptr, *presets = nullptr, *removeButton = nullptr;
    GtkWidget *sliders[dsp::kBands] = {};
    GtkWidget *values[dsp::kBands] = {};
    bool held[dsp::kBands] = {};             // slider being dragged
    GtkWidget *master = nullptr, *eq = nullptr, *filterType = nullptr, *interpolation = nullptr;
    GtkWidget *postGain = nullptr, *threshold = nullptr, *release = nullptr, *status = nullptr;
};
