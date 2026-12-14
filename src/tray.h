// SPDX-License-Identifier: GPL-3.0-or-later
// Status notifier icon with a menu.
#pragma once

#include "client.h"
#include "window.h"

#include <memory>

typedef struct _AppIndicator AppIndicator;

class Tray {
public:
    explicit Tray(Client &client);
    ~Tray();
    Tray(const Tray &) = delete;

    void refresh();                          // client state -> menu and window
    void showError(const std::string &message);
    void spectrum();
    void showWindow();

private:
    GtkWidget *item(const char *icon, const char *label, void (*action)(Tray &));

    Client &client;
    AppIndicator *indicator = nullptr;
    GtkWidget *menu = nullptr, *enabled = nullptr, *presets = nullptr;

    bool updating = false;
    std::vector<std::string> listed;         // presets in the menu
    std::string ticked;                      // the one marked as current
    GdkPixbuf *blank = nullptr;              // holds the place of a tick
    std::unique_ptr<Window> window;          // made when first asked for
};
