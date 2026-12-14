// SPDX-License-Identifier: GPL-3.0-or-later
#include "tray.h"

#ifdef PWEQ_AYATANA
#include <libayatana-appindicator/app-indicator.h>
#else
#include <libappindicator/app-indicator.h>
#endif

// libappindicator is what speaks the status notifier protocol to panels
G_GNUC_BEGIN_IGNORE_DEPRECATIONS

// A menu entry with an icon beside it. (Deprecated in GTK, but it is what panels
// are told the icons of.)
static GtkWidget *entryWithIcon(const char *icon, const char *label)
{
    GtkWidget *entry = gtk_image_menu_item_new_with_label(label);
    gtk_image_menu_item_set_image(GTK_IMAGE_MENU_ITEM(entry),
                                  gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_MENU));
    gtk_image_menu_item_set_always_show_image(GTK_IMAGE_MENU_ITEM(entry), TRUE);
    return entry;
}

GtkWidget *Tray::item(const char *icon, const char *label, void (*action)(Tray &))
{
    GtkWidget *entry = entryWithIcon(icon, label);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), entry);
    g_object_set_data(G_OBJECT(entry), "action", reinterpret_cast<gpointer>(action));
    g_signal_connect(entry, "activate", G_CALLBACK(+[](GtkMenuItem *source, gpointer self) {
                         auto *t = static_cast<Tray *>(self);
                         if (t->updating)
                             return;
                         auto run = reinterpret_cast<void (*)(Tray &)>(
                             g_object_get_data(G_OBJECT(source), "action"));
                         run(*t);
                     }),
                     this);
    return entry;
}

Tray::Tray(Client &client) : client(client)
{
    // our own icon if it is installed, else a standard one
    const char *icon = gtk_icon_theme_has_icon(gtk_icon_theme_get_default(), "pw-equalizer")
                           ? "pw-equalizer"
                           : "multimedia-volume-control";
    indicator = app_indicator_new("pw-equalizer", icon,
                                  APP_INDICATOR_CATEGORY_APPLICATION_STATUS);
    app_indicator_set_title(indicator, "PipeWire Equalizer");

    int width = 16, height = 16;
    gtk_icon_size_lookup(GTK_ICON_SIZE_MENU, &width, &height);
    blank = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, width, height);
    gdk_pixbuf_fill(blank, 0);               // transparent

    menu = gtk_menu_new();
    // says, and shows, whether the equalizer is on; a click switches it
    enabled = item("object-select-symbolic", "Enabled", [](Tray &t) { t.client.toggle(); });
    presets = item("view-list-symbolic", "Preset", [](Tray &) {});
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    item("focus-windows-symbolic", "Show window", [](Tray &t) { t.showWindow(); });
    item("window-close-symbolic", "Close tray icon", [](Tray &) { gtk_main_quit(); });
    refresh();
    gtk_widget_show_all(menu);
    app_indicator_set_menu(indicator, GTK_MENU(menu));
    app_indicator_set_status(indicator, APP_INDICATOR_STATUS_ACTIVE);
}

Tray::~Tray()
{
    window.reset();
    g_object_unref(indicator);
    g_object_unref(blank);
}

void Tray::refresh()
{
    const Client::State &state = client.state();
    updating = true;
    const bool on = state.params.master;
    gtk_menu_item_set_label(GTK_MENU_ITEM(enabled), on ? "Enabled" : "Disabled");
    gtk_image_set_from_icon_name(
        GTK_IMAGE(gtk_image_menu_item_get_image(GTK_IMAGE_MENU_ITEM(enabled))),
        on ? "object-select-symbolic" : "action-unavailable-symbolic", GTK_ICON_SIZE_MENU);

    std::vector<std::string> names;
    for (const Client::Preset &preset : state.presets)
        names.push_back(preset.name);
    // Rebuilt rather than edited: a panel keeps the old icon of an entry that
    // changes from a named one to the blank.
    if (names != listed || state.preset != ticked) {
        listed = names;
        ticked = state.preset;
        GtkWidget *list = gtk_menu_new();
        for (const std::string &name : names) {
            // Panels draw icons more reliably than check marks, and indent only
            // entries that have one: the rest get a blank to line the names up.
            GtkWidget *entry = entryWithIcon("object-select-symbolic", name.c_str());
            if (name != ticked)
                gtk_image_set_from_pixbuf(
                    GTK_IMAGE(gtk_image_menu_item_get_image(GTK_IMAGE_MENU_ITEM(entry))), blank);
            gtk_menu_shell_append(GTK_MENU_SHELL(list), entry);
            g_signal_connect(entry, "activate",
                             G_CALLBACK(+[](GtkMenuItem *source, gpointer self) {
                                 auto *t = static_cast<Tray *>(self);
                                 if (!t->updating)
                                     t->client.loadPreset(gtk_menu_item_get_label(source));
                             }),
                             this);
        }
        gtk_widget_show_all(list);
        gtk_menu_item_set_submenu(GTK_MENU_ITEM(presets), list);
    }
    updating = false;
    if (window)
        window->refresh();
}

void Tray::spectrum()
{
    if (window)
        window->spectrum();
}

void Tray::showError(const std::string &message)
{
    if (window)
        window->showError(message);
}

void Tray::showWindow()
{
    if (!window) {
        window = std::make_unique<Window>(client);
        // closing hides it; the icon stays
        g_signal_connect(window->widget, "delete-event",
                         G_CALLBACK(gtk_widget_hide_on_delete), nullptr);
    }
    window->present();
}

G_GNUC_END_IGNORE_DEPRECATIONS
