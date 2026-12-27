// SPDX-License-Identifier: GPL-3.0-or-later
#include "window.h"

#include "canvas.h" // the colours shared with the terminal interface
#include "shortcuts.h"

#include <algorithm>
#include <cmath>

namespace col = dracula;

static std::string decimal(double v)
{
    char buffer[32];
    g_ascii_formatd(buffer, sizeof(buffer), "%.1f", v);
    return buffer;
}

static std::string frequency(int band, bool units)
{
    const int f = int(dsp::kFreqs[band]);
    const std::string number = f < 1000 ? std::to_string(f)
                               : f % 1000 ? decimal(f / 1000.0)
                                          : std::to_string(f / 1000);
    if (units)
        return number + (f < 1000 ? " Hz" : " kHz");
    return f < 1000 ? number : number + "k";
}

static void colour(cairo_t *cr, unsigned rgb)
{
    cairo_set_source_rgb(cr, (rgb >> 16) / 255.0, ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0);
}

static void addClass(GtkWidget *w, const char *name)
{
    gtk_style_context_add_class(gtk_widget_get_style_context(w), name);
}

static void setClass(GtkWidget *w, const char *name, bool on)
{
    GtkStyleContext *style = gtk_widget_get_style_context(w);
    on ? gtk_style_context_add_class(style, name) : gtk_style_context_remove_class(style, name);
}

// The Dracula look of the terminal interface, whatever the GTK theme is
static void useStyle()
{
    static bool done = false;
    if (done)
        return;
    done = true;
    std::string css = R"(
window, dialog, .dialog-vbox, messagedialog box { background: @bg; color: @fg; }
decoration { background: @bg; }
headerbar { background: @bg; color: @fg; border-color: @current; box-shadow: none; }
label { color: @fg; }
tooltip, tooltip label { background: @current; color: @fg; }
button { background: @current; color: @cyan; border: none; border-radius: 4px;
         box-shadow: none; text-shadow: none; padding: 4px 10px; }
button label { color: @cyan; }
button:hover { background: @comment; }
button.plain label { color: @fg; }
button.danger label { color: @red; }
button.dim label { color: @comment; }
checkbutton label { color: @fg; font-weight: bold; }
checkbutton.off label { color: @red; }
checkbutton.option label { color: @fg; font-weight: normal; }
checkbutton check { background: @current; border: 1px solid @comment; box-shadow: none;
                    color: @green; -gtk-icon-shadow: none; }
checkbutton check:checked { border-color: @green; }
checkbutton.off check { border-color: @red; }
menu { background: @current; border: 1px solid @purple; padding: 4px 0; }
menu menuitem { padding: 3px 14px; }
menu menuitem label { color: @fg; }
menu menuitem:hover { background: @purple; }
menu menuitem:hover label { color: @bg; font-weight: bold; }
entry { background: @bg; color: @fg; border: 1px solid @comment; box-shadow: none;
        caret-color: @fg; }
entry:focus { border-color: @purple; }
scale trough { background: @current; border: none; min-width: 3px; }
scale highlight { background: @purple; border: none; }
scale slider { background: @fg; border: none; box-shadow: none; border-radius: 2px;
               min-width: 22px; min-height: 10px; margin: -4px -10px; }
scale.selected slider { background: @pink; }
scale.off highlight { background: @comment; }
.title { color: @purple; font-weight: bold; }
.comment { color: @comment; }
.notice { color: @orange; font-weight: bold; }
.selected { color: @pink; font-weight: bold; }
.keys { color: @yellow; }
)";
    const std::pair<const char *, unsigned> names[] = {
        {"@bg", col::background}, {"@current", col::current}, {"@fg", col::foreground},
        {"@comment", col::comment}, {"@cyan", col::cyan}, {"@green", col::green},
        {"@orange", col::orange}, {"@pink", col::pink}, {"@purple", col::purple},
        {"@red", col::red}, {"@yellow", col::yellow}};
    for (const auto &[name, rgb] : names) {
        char value[8];
        g_snprintf(value, sizeof(value), "#%06x", rgb);
        for (size_t at; (at = css.find(name)) != std::string::npos;)
            css.replace(at, strlen(name), value);
    }
    GtkCssProvider *provider = gtk_css_provider_new();
    gtk_css_provider_load_from_data(provider, css.c_str(), -1, nullptr);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
                                              GTK_STYLE_PROVIDER(provider),
                                              GTK_STYLE_PROVIDER_PRIORITY_USER + 1);
    g_object_unref(provider);
}

static GtkWidget *label(const char *text, const char *style = nullptr)
{
    GtkWidget *l = gtk_label_new(text);
    if (style)
        addClass(l, style);
    return l;
}

static GtkWidget *button(const char *text, const char *style)
{
    GtkWidget *b = gtk_button_new_with_label(text);
    gtk_widget_set_can_focus(b, FALSE);
    if (style)
        addClass(b, style);
    return b;
}

static int bandOf(GtkWidget *w) { return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "band")); }

Window::Window(Client &client) : client(client)
{
    useStyle();
    build();
    refresh();
}

Window::~Window()
{
    if (unitsSource)
        g_source_remove(unitsSource);
    gtk_widget_destroy(widget);
}

void Window::build()
{
    widget = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(widget), "PipeWire Equalizer");
    gtk_window_set_icon_name(GTK_WINDOW(widget), "pw-equalizer");
    gtk_window_set_default_size(GTK_WINDOW(widget), 1000, 560);
    gtk_container_set_border_width(GTK_CONTAINER(widget), 10);

    GtkWidget *layout = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_add(GTK_CONTAINER(widget), layout);
    auto start = [](GtkWidget *box, GtkWidget *child) {
        gtk_box_pack_start(GTK_BOX(box), child, FALSE, FALSE, 0);
    };
    auto end = [](GtkWidget *box, GtkWidget *child) { // packed right to left
        gtk_box_pack_end(GTK_BOX(box), child, FALSE, FALSE, 0);
    };

    // header: the two switches, Shortcuts in the middle, the presets
    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(layout), top, FALSE, FALSE, 0);
    enabled = gtk_check_button_new_with_label("Equalizer");
    gtk_widget_set_can_focus(enabled, FALSE);
    start(top, enabled);
    visualizer = gtk_check_button_new_with_label("Visualizer");
    gtk_widget_set_can_focus(visualizer, FALSE);
    addClass(visualizer, "option");
    start(top, visualizer);
    GtkWidget *shortcuts = button("Shortcuts", nullptr);
    gtk_box_set_center_widget(GTK_BOX(top), shortcuts);
    removeButton = button("Delete", "danger");
    end(top, removeButton);
    GtkWidget *saveButton = button("Save as", nullptr);
    end(top, saveButton);
    presetButton = gtk_menu_button_new();
    gtk_widget_set_can_focus(presetButton, FALSE);
    addClass(presetButton, "plain");
    presetLabel = label("");
    gtk_label_set_xalign(GTK_LABEL(presetLabel), 0);
    gtk_label_set_width_chars(GTK_LABEL(presetLabel), 12);
    gtk_label_set_max_width_chars(GTK_LABEL(presetLabel), 12);
    gtk_label_set_ellipsize(GTK_LABEL(presetLabel), PANGO_ELLIPSIZE_END);
    gtk_container_add(GTK_CONTAINER(presetButton), presetLabel);
    presetMenu = gtk_menu_new();
    gtk_menu_button_set_popup(GTK_MENU_BUTTON(presetButton), presetMenu);
    end(top, presetButton);
    end(top, label("Preset", "comment"));

    // warnings and messages, when there are any
    notice = label("", "notice");
    gtk_label_set_xalign(GTK_LABEL(notice), 0);
    gtk_label_set_line_wrap(GTK_LABEL(notice), TRUE);
    gtk_widget_set_no_show_all(notice, TRUE);
    gtk_box_pack_end(GTK_BOX(layout), notice, FALSE, FALSE, 0);

    curve = gtk_drawing_area_new();
    gtk_widget_set_size_request(curve, -1, 150);
    gtk_box_pack_start(GTK_BOX(layout), curve, TRUE, TRUE, 0);
    g_signal_connect(curve, "draw", G_CALLBACK(+[](GtkWidget *, cairo_t *cr, gpointer self) {
                         static_cast<Window *>(self)->drawCurve(cr);
                         return TRUE;
                     }),
                     this);

    GtkWidget *bands = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_set_homogeneous(GTK_BOX(bands), TRUE);
    gtk_box_pack_start(GTK_BOX(layout), bands, TRUE, TRUE, 0);

    // The whole column of a band reacts to clicks and the wheel.
    auto press = +[](GtkWidget *w, GdkEventButton *e, gpointer self) -> gboolean {
        auto *window = static_cast<Window *>(self);
        if (GTK_IS_RANGE(w))
            window->held[bandOf(w)] = true;
        if (e->button == 1)
            window->select(bandOf(w));
        return FALSE;
    };
    auto release = +[](GtkWidget *w, GdkEventButton *, gpointer self) -> gboolean {
        static_cast<Window *>(self)->held[bandOf(w)] = false;
        return FALSE;
    };
    auto scroll = +[](GtkWidget *w, GdkEventScroll *e, gpointer self) -> gboolean {
        auto *window = static_cast<Window *>(self);
        int steps = 0;
        if (e->direction == GDK_SCROLL_UP)
            steps = 1;
        else if (e->direction == GDK_SCROLL_DOWN)
            steps = -1;
        else if (e->direction == GDK_SCROLL_SMOOTH) {
            window->scrolled -= e->delta_y;
            steps = int(window->scrolled);
            window->scrolled -= steps;
        }
        const int i = bandOf(w);
        window->select(i);
        if (steps)
            window->setGain(i, window->client.state().params.gains[i] + 0.5 * steps);
        return TRUE;
    };

    for (int i = 0; i < dsp::kBands; i++) {
        values[i] = label("");
        sliders[i] = gtk_scale_new_with_range(GTK_ORIENTATION_VERTICAL, -12, 12, 0.1);
        gtk_range_set_inverted(GTK_RANGE(sliders[i]), TRUE);
        gtk_range_set_increments(GTK_RANGE(sliders[i]), 0.1, 1);
        gtk_scale_set_draw_value(GTK_SCALE(sliders[i]), FALSE);
        gtk_widget_set_can_focus(sliders[i], FALSE);
        gtk_widget_set_size_request(sliders[i], -1, 180);
        frequencies[i] = label(frequency(i, false).c_str(), "comment");
        // the units must not make the window any harder to shrink
        for (GtkWidget *l : {values[i], frequencies[i]}) {
            gtk_label_set_width_chars(GTK_LABEL(l), 4);
            gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
        }

        GtkWidget *column = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        gtk_box_pack_start(GTK_BOX(column), values[i], FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(column), sliders[i], TRUE, TRUE, 0);
        gtk_box_pack_start(GTK_BOX(column), frequencies[i], FALSE, FALSE, 0);
        GtkWidget *area = gtk_event_box_new();
        gtk_event_box_set_visible_window(GTK_EVENT_BOX(area), FALSE);
        gtk_container_add(GTK_CONTAINER(area), column);
        gtk_box_pack_start(GTK_BOX(bands), area, TRUE, TRUE, 0);

        for (GtkWidget *w : {sliders[i], area}) {
            g_object_set_data(G_OBJECT(w), "band", GINT_TO_POINTER(i));
            gtk_widget_add_events(w, GDK_BUTTON_PRESS_MASK | GDK_SCROLL_MASK);
            g_signal_connect(w, "scroll-event", G_CALLBACK(scroll), this);
        }
        g_signal_connect(area, "button-press-event", G_CALLBACK(press), this);
        g_signal_connect(sliders[i], "button-press-event", G_CALLBACK(press), this);
        g_signal_connect(sliders[i], "button-release-event", G_CALLBACK(release), this);
        g_signal_connect(sliders[i], "value-changed",
                         G_CALLBACK(+[](GtkRange *range, gpointer self) {
                             auto *w = static_cast<Window *>(self);
                             if (!w->updating)
                                 w->setGain(bandOf(GTK_WIDGET(range)), gtk_range_get_value(range));
                         }),
                         this);
    }

    g_signal_connect(bands, "size-allocate",
                     G_CALLBACK(+[](GtkWidget *, GdkRectangle *area, gpointer self) {
                         static_cast<Window *>(self)->fitUnits(area->width);
                     }),
                     this);

    auto clicked = [this](GtkWidget *b, void (*action)(Window &)) {
        g_object_set_data(G_OBJECT(b), "action", reinterpret_cast<gpointer>(action));
        g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *source, gpointer self) {
                             auto *w = static_cast<Window *>(self);
                             w->message.clear();
                             reinterpret_cast<void (*)(Window &)>(
                                 g_object_get_data(G_OBJECT(source), "action"))(*w);
                             w->refresh();
                         }),
                         this);
    };
    clicked(saveButton, [](Window &w) { w.savePreset(); });
    clicked(removeButton, [](Window &w) { w.deletePreset(); });
    clicked(shortcuts, [](Window &w) { w.showShortcuts(); });
    g_signal_connect(visualizer, "toggled", G_CALLBACK(+[](GtkToggleButton *b, gpointer self) {
                         auto *w = static_cast<Window *>(self);
                         if (w->updating)
                             return;
                         const bool on = gtk_toggle_button_get_active(b);
                         w->client.change([on](dsp::Params &p) { p.visualizer = on; });
                         w->refresh();
                     }),
                     this);

    g_signal_connect(enabled, "toggled", G_CALLBACK(+[](GtkToggleButton *b, gpointer self) {
                         auto *w = static_cast<Window *>(self);
                         if (w->updating)
                             return;
                         const bool on = gtk_toggle_button_get_active(b);
                         w->message.clear();
                         w->client.change([on](dsp::Params &p) { p.master = on; });
                         w->refresh();
                     }),
                     this);
    g_signal_connect(widget, "key-press-event",
                     G_CALLBACK(+[](GtkWidget *, GdkEventKey *e, gpointer self) -> gboolean {
                         return static_cast<Window *>(self)->key(*e);
                     }),
                     this);
    // the visualiser only runs while the window is on screen
    g_signal_connect(widget, "map", G_CALLBACK(+[](GtkWidget *, gpointer self) {
                         static_cast<Window *>(self)->client.watchSpectrum(true);
                     }),
                     this);
    g_signal_connect(widget, "unmap", G_CALLBACK(+[](GtkWidget *, gpointer self) {
                         static_cast<Window *>(self)->client.watchSpectrum(false);
                     }),
                     this);

    gtk_widget_show_all(layout);
}

// The same keys as in the terminal interface
bool Window::key(const GdkEventKey &e)
{
    if (e.state & GDK_CONTROL_MASK) {
        if (e.keyval != GDK_KEY_w && e.keyval != GDK_KEY_q)
            return false;
        gtk_window_close(GTK_WINDOW(widget));
        return true;
    }
    if (e.state & GDK_MOD1_MASK)
        return false;
    message.clear();
    const double gain = client.state().params.gains[band];
    switch (e.keyval) {
    case GDK_KEY_Left: case GDK_KEY_KP_Left: case GDK_KEY_h: select(band - 1); break;
    case GDK_KEY_Right: case GDK_KEY_KP_Right: case GDK_KEY_l: select(band + 1); break;
    case GDK_KEY_Home: case GDK_KEY_KP_Home: select(0); break;
    case GDK_KEY_End: case GDK_KEY_KP_End: select(dsp::kBands - 1); break;
    case GDK_KEY_Up: case GDK_KEY_KP_Up: case GDK_KEY_k: setGain(band, gain + 0.1); break;
    case GDK_KEY_Down: case GDK_KEY_KP_Down: case GDK_KEY_j: setGain(band, gain - 0.1); break;
    case GDK_KEY_Page_Up: case GDK_KEY_KP_Page_Up: case GDK_KEY_K: setGain(band, gain + 1); break;
    case GDK_KEY_Page_Down: case GDK_KEY_KP_Page_Down: case GDK_KEY_J: setGain(band, gain - 1); break;
    case GDK_KEY_0: case GDK_KEY_KP_0: setGain(band, 0); break;
    case GDK_KEY_e: client.toggle(); break;
    case GDK_KEY_p: openPresets(); break;
    case GDK_KEY_v: client.change([](dsp::Params &p) { p.visualizer = !p.visualizer; }); break;
    case GDK_KEY_question: case GDK_KEY_F1: showShortcuts(); break;
    case GDK_KEY_s: savePreset(); break;
    case GDK_KEY_x: deletePreset(); break;
    case GDK_KEY_q: case GDK_KEY_Escape: gtk_window_close(GTK_WINDOW(widget)); return true;
    default: return false;
    }
    refresh();
    return true;
}

// Units are shown if the longest value fits its column with them.
void Window::fitUnits(int width)
{
    PangoLayout *text = gtk_widget_create_pango_layout(widget, nullptr);
    pango_layout_set_markup(text, "<b>-12.0 dB</b>", -1); // the selected one is bold
    int longest = 0;
    pango_layout_get_pixel_size(text, &longest, nullptr);
    g_object_unref(text);

    const bool fits = width / dsp::kBands >= longest + 2;
    if (fits == units)
        return;
    units = fits;
    if (!unitsSource)                        // not while GTK is still laying out
        unitsSource = g_idle_add(
            [](gpointer self) -> gboolean {
                auto *w = static_cast<Window *>(self);
                w->unitsSource = 0;
                w->refresh();
                return G_SOURCE_REMOVE;
            },
            this);
}

void Window::select(int i)
{
    band = std::clamp(i, 0, dsp::kBands - 1);
    refresh();
}

void Window::setGain(int i, double db)
{
    message.clear();
    band = i;
    client.setGain(i, std::clamp(std::round(db * 10) / 10, -12.0, 12.0));
    refresh();
}

// The live spectrum with the requested frequency response over it
void Window::drawCurve(cairo_t *cr)
{
    const dsp::Params &p = client.state().params;
    const double width = gtk_widget_get_allocated_width(curve);
    const double height = gtk_widget_get_allocated_height(curve);
    const double left = units ? 54 : 34, right = width - 6, top = 8, bottom = height - 8, range = 15;
    auto yOf = [&](double db) { return (top + bottom) / 2 - db / range * (bottom - top) / 2; };

    cairo_set_line_width(cr, 1);
    PangoLayout *text = gtk_widget_create_pango_layout(curve, nullptr);
    for (int db = -12; db <= 12; db += 6) {
        colour(cr, col::current);
        cairo_move_to(cr, left, std::floor(yOf(db)) + 0.5);
        cairo_line_to(cr, right, std::floor(yOf(db)) + 0.5);
        cairo_stroke(cr);

        int w = 0, h = 0;
        pango_layout_set_text(text, (std::to_string(db) + (units ? " dB" : "")).c_str(), -1);
        pango_layout_get_pixel_size(text, &w, &h);
        colour(cr, col::comment);
        cairo_move_to(cr, left - 6 - w, yOf(db) - h / 2.0);
        pango_cairo_show_layout(cr, text);
    }
    g_object_unref(text);

    // bars mirrored above and below 0 dB, green blending to yellow and red at the tips
    const double step = (right - left) / dsp::kBars, half = (bottom - top) / 2;
    cairo_pattern_t *gradient = cairo_pattern_create_linear(0, yOf(0) - half, 0, yOf(0) + half);
    for (const col::LevelStop &stop : col::kLevelStops) {
        for (const double offset : {0.5 - stop.level / 2, 0.5 + stop.level / 2})
            cairo_pattern_add_color_stop_rgb(gradient, offset, ((stop.colour >> 16) & 0xff) / 255.0,
                                             ((stop.colour >> 8) & 0xff) / 255.0,
                                             (stop.colour & 0xff) / 255.0);
    }
    for (int i = 0; p.visualizer && i < dsp::kBars; i++) {
        const double h = std::min(client.spectrum()[i], 1.0f) * half;
        if (h > 0)
            cairo_rectangle(cr, left + i * step + 1, yOf(0) - h, std::max(1.0, step - 2), 2 * h);
    }
    cairo_set_source(cr, gradient);
    cairo_fill(cr);
    cairo_pattern_destroy(gradient);

    const dsp::Curve target(p.gains);
    for (int x = 0; x <= int(right - left); x++) {
        const double f = 20 * std::pow(1000.0, x / (right - left)); // 20 Hz .. 20 kHz
        cairo_line_to(cr, left + x, yOf(std::clamp(target.at(f), -range, range)));
    }
    // a dark edge keeps the curve readable over the bright bars
    colour(cr, col::background);
    cairo_set_line_width(cr, 5);
    cairo_stroke_preserve(cr);
    colour(cr, p.master ? col::purple : col::comment);
    cairo_set_line_width(cr, 2);
    cairo_stroke(cr);
}

void Window::spectrum()
{
    gtk_widget_queue_draw(curve);
}

void Window::refresh()
{
    const Client::State &state = client.state();
    const dsp::Params &p = state.params;
    updating = true;

    std::vector<std::string> names;
    for (const Client::Preset &preset : state.presets)
        names.push_back(preset.own ? preset.name + "  (yours)" : preset.name);
    if (names != listed) {
        listed = names;
        GList *old = gtk_container_get_children(GTK_CONTAINER(presetMenu));
        g_list_free_full(old, reinterpret_cast<GDestroyNotify>(gtk_widget_destroy));
        for (size_t i = 0; i < names.size(); i++) {
            GtkWidget *item = gtk_menu_item_new_with_label(names[i].c_str());
            g_object_set_data_full(G_OBJECT(item), "preset",
                                   g_strdup(state.presets[i].name.c_str()), g_free);
            gtk_menu_shell_append(GTK_MENU_SHELL(presetMenu), item);
            g_signal_connect(item, "activate", G_CALLBACK(+[](GtkMenuItem *source, gpointer self) {
                                 auto *w = static_cast<Window *>(self);
                                 w->message.clear();
                                 w->client.loadPreset(static_cast<const char *>(
                                     g_object_get_data(G_OBJECT(source), "preset")));
                             }),
                             this);
        }
        gtk_widget_show_all(presetMenu);
    }

    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(visualizer), p.visualizer);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(enabled), p.master);
    setClass(enabled, "off", !p.master);
    const bool warning = state.status.starts_with("Error");
    const std::string shown = !message.empty() ? message : warning ? state.status : std::string();
    gtk_label_set_text(GTK_LABEL(notice), shown.c_str());
    gtk_widget_set_visible(notice, !shown.empty());
    gtk_label_set_text(GTK_LABEL(presetLabel),
                       ((state.preset.empty() ? "Custom" : state.preset) + "  ▾").c_str());
    const Client::Preset *selected = client.preset(state.preset);
    setClass(removeButton, "dim", !(selected && selected->own));

    for (int i = 0; i < dsp::kBands; i++) {
        if (!held[i])
            gtk_range_set_value(GTK_RANGE(sliders[i]), p.gains[i]);
        const std::string value = decimal(p.gains[i]) + (units ? " dB" : "");
        gtk_label_set_text(GTK_LABEL(values[i]), value.c_str());
        gtk_label_set_text(GTK_LABEL(frequencies[i]), frequency(i, units).c_str());
        setClass(values[i], "selected", i == band);
        setClass(frequencies[i], "selected", i == band);
        setClass(sliders[i], "selected", i == band);
        setClass(sliders[i], "off", !p.master);
    }
    gtk_widget_queue_draw(curve);
    updating = false;
}

void Window::showError(const std::string &error)
{
    message = error;
    refresh();
}

void Window::openPresets()
{
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(presetButton), TRUE);
    // start on the current preset
    GList *items = gtk_container_get_children(GTK_CONTAINER(presetMenu));
    for (GList *item = items; item; item = item->next)
        if (client.state().preset
            == static_cast<const char *>(g_object_get_data(G_OBJECT(item->data), "preset")))
            gtk_menu_shell_select_item(GTK_MENU_SHELL(presetMenu), GTK_WIDGET(item->data));
    g_list_free(items);
}

// A modal question; y and n answer it, as in the terminal
bool Window::confirm(const std::string &title, const std::string &question)
{
    GtkWidget *dialog = gtk_dialog_new_with_buttons(title.c_str(), GTK_WINDOW(widget),
                                                    GTK_DIALOG_MODAL, "Yes", GTK_RESPONSE_YES,
                                                    "No", GTK_RESPONSE_NO, nullptr);
    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(content), 14);
    gtk_container_add(GTK_CONTAINER(content), label(question.c_str()));
    g_signal_connect(dialog, "key-press-event",
                     G_CALLBACK(+[](GtkWidget *d, GdkEventKey *e, gpointer) -> gboolean {
                         const bool yes = e->keyval == GDK_KEY_y || e->keyval == GDK_KEY_Y;
                         if (!yes && e->keyval != GDK_KEY_n && e->keyval != GDK_KEY_N)
                             return FALSE;
                         gtk_dialog_response(GTK_DIALOG(d), yes ? GTK_RESPONSE_YES : GTK_RESPONSE_NO);
                         return TRUE;
                     }),
                     nullptr);
    gtk_widget_show_all(content);
    const bool yes = gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_YES;
    gtk_widget_destroy(dialog);
    return yes;
}

void Window::savePreset()
{
    GtkWidget *dialog = gtk_dialog_new_with_buttons("Save preset", GTK_WINDOW(widget),
                                                    GTK_DIALOG_MODAL, "Cancel",
                                                    GTK_RESPONSE_CANCEL, "Save",
                                                    GTK_RESPONSE_OK, nullptr);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_OK);
    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(content), 14);
    gtk_box_set_spacing(GTK_BOX(content), 6);
    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    gtk_container_add(GTK_CONTAINER(content), label("Preset name"));
    gtk_container_add(GTK_CONTAINER(content), entry);
    gtk_widget_show_all(content);

    std::string name;
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_OK) {
        char *text = g_strdup(gtk_entry_get_text(GTK_ENTRY(entry)));
        name = g_strstrip(text);
        g_free(text);
    }
    gtk_widget_destroy(dialog);

    if (name.empty())
        return;
    const Client::Preset *existing = client.preset(name);
    if (existing && existing->own && !confirm("Replace preset", "Replace \"" + name + "\"?"))
        return;
    client.savePreset(name);
}

void Window::deletePreset()
{
    const Client::Preset *selected = client.preset(client.state().preset);
    if (!selected || !selected->own) {
        message = "Load one of your saved presets first; built-in ones stay.";
        return;
    }
    const std::string name = selected->name;
    if (confirm("Delete preset", "Delete \"" + name + "\"?"))
        client.deletePreset(name);
}

void Window::showShortcuts()
{
    GtkWidget *dialog = gtk_dialog_new_with_buttons("Shortcuts", GTK_WINDOW(widget),
                                                    GTK_DIALOG_MODAL, nullptr, nullptr);
    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(content), 14);
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 24);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 4);
    int row = 0;
    for (const Shortcut &shortcut : kShortcuts) {
        GtkWidget *keys = label(shortcut.keys, "keys"), *action = label(shortcut.action);
        gtk_label_set_xalign(GTK_LABEL(keys), 0);
        gtk_label_set_xalign(GTK_LABEL(action), 0);
        gtk_grid_attach(GTK_GRID(grid), keys, 0, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), action, 1, row++, 1, 1);
    }
    gtk_container_add(GTK_CONTAINER(content), grid);
    // not one of the dialog's own buttons, which sit to the right
    GtkWidget *close = gtk_button_new_with_label("Close");
    gtk_widget_set_halign(close, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(close, 14);
    gtk_container_add(GTK_CONTAINER(content), close);
    g_signal_connect(close, "clicked", G_CALLBACK(+[](GtkButton *, gpointer d) {
                         gtk_dialog_response(GTK_DIALOG(d), GTK_RESPONSE_CLOSE);
                     }),
                     dialog);
    g_signal_connect(dialog, "key-press-event",
                     G_CALLBACK(+[](GtkWidget *d, GdkEventKey *e, gpointer) -> gboolean {
                         if (e->keyval != GDK_KEY_q && e->keyval != GDK_KEY_question)
                             return FALSE;
                         gtk_dialog_response(GTK_DIALOG(d), GTK_RESPONSE_CLOSE);
                         return TRUE;
                     }),
                     nullptr);
    gtk_widget_show_all(content);
    gtk_widget_grab_focus(close);            // so that Enter closes it
    gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
}

void Window::present()
{
    gtk_window_present(GTK_WINDOW(widget));
}
