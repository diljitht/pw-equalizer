// SPDX-License-Identifier: GPL-3.0-or-later
#include "tray.h"

#ifdef PWEQ_AYATANA
#include <libayatana-appindicator/app-indicator.h>
#else
#include <libappindicator/app-indicator.h>
#endif

// libappindicator is what speaks the status notifier protocol to panels
G_GNUC_BEGIN_IGNORE_DEPRECATIONS

GtkWidget *Tray::item(GtkWidget *target, const char *label, void (*action)(Tray &))
{
    GtkWidget *entry = gtk_menu_item_new_with_label(label);
    gtk_menu_shell_append(GTK_MENU_SHELL(target), entry);
    g_object_set_data(G_OBJECT(entry), "action", reinterpret_cast<gpointer>(action));
    g_signal_connect(entry, "activate", G_CALLBACK(+[](GtkMenuItem *source, gpointer self) {
                         auto run = reinterpret_cast<void (*)(Tray &)>(
                             g_object_get_data(G_OBJECT(source), "action"));
                         run(*static_cast<Tray *>(self));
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

    menu = gtk_menu_new();
    enabled = gtk_check_menu_item_new_with_label("Enabled");
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), enabled);
    g_signal_connect(enabled, "toggled", G_CALLBACK(+[](GtkCheckMenuItem *, gpointer self) {
                         auto *t = static_cast<Tray *>(self);
                         if (!t->updating)
                             t->client.toggle();
                     }),
                     this);
    presets = gtk_menu_item_new_with_label("Preset");
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), presets);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    item(menu, "Show window", [](Tray &t) { t.showWindow(); });
    item(menu, "Close tray icon", [](Tray &) { gtk_main_quit(); });
    item(menu, "Stop equalizer", [](Tray &t) { t.client.quitDaemon(); });
    refresh();
    gtk_widget_show_all(menu);
    app_indicator_set_menu(indicator, GTK_MENU(menu));
    app_indicator_set_status(indicator, APP_INDICATOR_STATUS_ACTIVE);
}

Tray::~Tray()
{
    window.reset();
    g_object_unref(indicator);
}

void Tray::refresh()
{
    const Client::State &state = client.state();
    updating = true;
    gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(enabled), state.params.master);

    std::vector<std::string> names;
    for (const Client::Preset &preset : state.presets)
        names.push_back(preset.name);
    if (names != listed) {
        listed = names;
        GtkWidget *list = gtk_menu_new();
        for (const std::string &name : names) {
            GtkWidget *entry = gtk_check_menu_item_new_with_label(name.c_str());
            gtk_check_menu_item_set_draw_as_radio(GTK_CHECK_MENU_ITEM(entry), TRUE);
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
    GtkWidget *list = gtk_menu_item_get_submenu(GTK_MENU_ITEM(presets));
    if (list) {
        GList *entries = gtk_container_get_children(GTK_CONTAINER(list));
        for (GList *e = entries; e; e = e->next)
            gtk_check_menu_item_set_active(
                GTK_CHECK_MENU_ITEM(e->data),
                state.preset == gtk_menu_item_get_label(GTK_MENU_ITEM(e->data)));
        g_list_free(entries);
    }
    updating = false;
    if (window)
        window->refresh();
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
