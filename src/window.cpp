// SPDX-License-Identifier: GPL-3.0-or-later
#include "window.h"

#include <algorithm>
#include <cmath>

static std::string decimal(double v)
{
    char buffer[32];
    g_ascii_formatd(buffer, sizeof(buffer), "%.1f", v);
    return buffer;
}

Window::Window(Client &client) : client(client)
{
    build();
    refresh();
}

Window::~Window()
{
    gtk_widget_destroy(widget);
}

void Window::build()
{
    widget = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(widget), "PipeWire Equalizer");
    gtk_window_set_icon_name(GTK_WINDOW(widget), "pw-equalizer");
    gtk_window_set_default_size(GTK_WINDOW(widget), 860, 560);
    gtk_container_set_border_width(GTK_CONTAINER(widget), 10);

    GtkWidget *layout = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_add(GTK_CONTAINER(widget), layout);

    auto row = [layout] {
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_pack_start(GTK_BOX(layout), box, FALSE, FALSE, 0);
        return box;
    };
    auto start = [](GtkWidget *box, GtkWidget *child) {
        gtk_box_pack_start(GTK_BOX(box), child, FALSE, FALSE, 0);
    };
    auto end = [](GtkWidget *box, GtkWidget *child) { // packed right to left
        gtk_box_pack_end(GTK_BOX(box), child, FALSE, FALSE, 0);
    };

    GtkWidget *top = row();
    master = gtk_check_button_new_with_mnemonic("_Enabled");
    start(top, master);
    removeButton = gtk_button_new_with_mnemonic("_Delete");
    end(top, removeButton);
    GtkWidget *saveButton = gtk_button_new_with_mnemonic("_Save as…");
    end(top, saveButton);
    presets = gtk_combo_box_text_new();
    gtk_widget_set_size_request(presets, 180, -1);
    end(top, presets);
    end(top, gtk_label_new("Preset"));

    curve = gtk_drawing_area_new();
    gtk_widget_set_size_request(curve, -1, 130);
    gtk_box_pack_start(GTK_BOX(layout), curve, TRUE, TRUE, 0);
    g_signal_connect(curve, "draw", G_CALLBACK(+[](GtkWidget *, cairo_t *cr, gpointer self) {
                         static_cast<Window *>(self)->drawCurve(cr);
                         return TRUE;
                     }),
                     this);

    GtkWidget *bands = gtk_grid_new();
    gtk_grid_set_column_homogeneous(GTK_GRID(bands), TRUE);
    gtk_grid_set_row_spacing(GTK_GRID(bands), 4);
    gtk_box_pack_start(GTK_BOX(layout), bands, TRUE, TRUE, 0);
    for (int i = 0; i < dsp::kBands; i++) {
        values[i] = gtk_label_new("");
        sliders[i] = gtk_scale_new_with_range(GTK_ORIENTATION_VERTICAL, -12, 12, 0.1);
        gtk_range_set_inverted(GTK_RANGE(sliders[i]), TRUE);
        gtk_range_set_increments(GTK_RANGE(sliders[i]), 0.1, 1);
        gtk_scale_set_draw_value(GTK_SCALE(sliders[i]), FALSE);
        gtk_scale_set_has_origin(GTK_SCALE(sliders[i]), TRUE);
        gtk_widget_set_size_request(sliders[i], -1, 180);
        gtk_widget_set_vexpand(sliders[i], TRUE);
        const int f = int(dsp::kFreqs[i]);
        const std::string name = f < 1000 ? std::to_string(f)
                                 : f % 1000 ? decimal(f / 1000.0) + "k"
                                            : std::to_string(f / 1000) + "k";
        gtk_grid_attach(GTK_GRID(bands), values[i], i, 0, 1, 1);
        gtk_grid_attach(GTK_GRID(bands), sliders[i], i, 1, 1, 1);
        gtk_grid_attach(GTK_GRID(bands), gtk_label_new(name.c_str()), i, 2, 1, 1);

        g_object_set_data(G_OBJECT(sliders[i]), "band", GINT_TO_POINTER(i));
        g_signal_connect(sliders[i], "value-changed",
                         G_CALLBACK(+[](GtkRange *range, gpointer self) {
                             static_cast<Window *>(self)->sliderMoved(
                                 GPOINTER_TO_INT(g_object_get_data(G_OBJECT(range), "band")));
                         }),
                         this);
        // Updates from elsewhere must not pull a slider out of the user's hand.
        auto holding = +[](GtkWidget *w, GdkEventButton *e, gpointer self) -> gboolean {
            const int band = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "band"));
            static_cast<Window *>(self)->held[band] = e->type != GDK_BUTTON_RELEASE;
            return FALSE;
        };
        g_signal_connect(sliders[i], "button-press-event", G_CALLBACK(holding), this);
        g_signal_connect(sliders[i], "button-release-event", G_CALLBACK(holding), this);
    }

    GtkWidget *options = row();
    eq = gtk_check_button_new_with_mnemonic("E_qualizer");
    start(options, eq);
    filterType = gtk_combo_box_text_new();
    for (const char *name : {"FIR minimum phase", "IIR 4th order", "IIR 6th order",
                             "IIR 8th order", "IIR 10th order", "IIR 12th order"})
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(filterType), name);
    start(options, filterType);
    interpolation = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(interpolation), "PCHIP");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(interpolation), "Modified Akima");
    start(options, interpolation);

    auto spin = [](double lo, double hi) {
        GtkWidget *s = gtk_spin_button_new_with_range(lo, hi, 0.5);
        gtk_spin_button_set_digits(GTK_SPIN_BUTTON(s), 1);
        gtk_entry_set_width_chars(GTK_ENTRY(s), 5);
        return s;
    };
    postGain = spin(-15, 15);
    threshold = spin(-60, -0.1);
    release = spin(1.5, 500);
    end(options, gtk_label_new("ms"));
    end(options, release);
    end(options, gtk_label_new("dB"));
    end(options, threshold);
    end(options, gtk_label_new("Limiter"));
    end(options, gtk_label_new("dB "));
    end(options, postGain);
    end(options, gtk_label_new("Post gain"));

    status = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(status), 0);
    gtk_label_set_ellipsize(GTK_LABEL(status), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(layout), status, FALSE, FALSE, 0);

    g_signal_connect(presets, "changed", G_CALLBACK(+[](GtkComboBox *box, gpointer self) {
                         auto *w = static_cast<Window *>(self);
                         char *name = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(box));
                         if (!w->updating && name)
                             w->client.loadPreset(name);
                         g_free(name);
                     }),
                     this);
    g_signal_connect(saveButton, "clicked", G_CALLBACK(+[](GtkButton *, gpointer self) {
                         static_cast<Window *>(self)->savePreset();
                     }),
                     this);
    g_signal_connect(removeButton, "clicked", G_CALLBACK(+[](GtkButton *, gpointer self) {
                         static_cast<Window *>(self)->deletePreset();
                     }),
                     this);

    // Each control edits only its own setting.
    auto changed = +[](GtkWidget *source, gpointer self) {
        auto *w = static_cast<Window *>(self);
        if (w->updating)
            return;
        w->client.change([w, source](dsp::Params &p) {
            auto checked = [](GtkWidget *b) {
                return bool(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b)));
            };
            auto chosen = [](GtkWidget *c) { return gtk_combo_box_get_active(GTK_COMBO_BOX(c)); };
            auto value = [](GtkWidget *s) {
                return std::round(gtk_spin_button_get_value(GTK_SPIN_BUTTON(s)) * 10) / 10;
            };
            if (source == w->master) p.master = checked(source);
            else if (source == w->eq) p.eq = checked(source);
            else if (source == w->filterType) p.filterType = chosen(source);
            else if (source == w->interpolation) p.interpolation = chosen(source);
            else if (source == w->postGain) p.postGain = value(source);
            else if (source == w->threshold) p.limThreshold = value(source);
            else if (source == w->release) p.limRelease = value(source);
        });
        w->refresh();
    };
    g_signal_connect(master, "toggled", G_CALLBACK(changed), this);
    g_signal_connect(eq, "toggled", G_CALLBACK(changed), this);
    g_signal_connect(filterType, "changed", G_CALLBACK(changed), this);
    g_signal_connect(interpolation, "changed", G_CALLBACK(changed), this);
    g_signal_connect(postGain, "value-changed", G_CALLBACK(changed), this);
    g_signal_connect(threshold, "value-changed", G_CALLBACK(changed), this);
    g_signal_connect(release, "value-changed", G_CALLBACK(changed), this);

    // Ctrl+W and Ctrl+Q close the window
    g_signal_connect(widget, "key-press-event",
                     G_CALLBACK(+[](GtkWidget *w, GdkEventKey *e, gpointer) -> gboolean {
                         if (!(e->state & GDK_CONTROL_MASK)
                             || (e->keyval != GDK_KEY_w && e->keyval != GDK_KEY_q))
                             return FALSE;
                         gtk_window_close(GTK_WINDOW(w));
                         return TRUE;
                     }),
                     nullptr);

    gtk_widget_show_all(layout);
}

// The frequency response the sliders ask for, on a log frequency axis,
// in the colours of the GTK theme
void Window::drawCurve(cairo_t *cr)
{
    const dsp::Params &p = client.state().params;
    const double width = gtk_widget_get_allocated_width(curve);
    const double height = gtk_widget_get_allocated_height(curve);
    const double left = 34, right = width - 6, top = 6, bottom = height - 6, range = 15;
    auto yOf = [&](double db) { return (top + bottom) / 2 - db / range * (bottom - top) / 2; };

    GtkStyleContext *style = gtk_widget_get_style_context(curve);
    GdkRGBA text, accent;
    gtk_style_context_get_color(style, GTK_STATE_FLAG_NORMAL, &text);
    if (!gtk_style_context_lookup_color(style, "theme_selected_bg_color", &accent))
        accent = text;

    cairo_set_line_width(cr, 1);
    PangoLayout *label = gtk_widget_create_pango_layout(curve, nullptr);
    for (int db = -12; db <= 12; db += 6) {
        cairo_set_source_rgba(cr, text.red, text.green, text.blue, 0.18);
        cairo_move_to(cr, left, std::floor(yOf(db)) + 0.5);
        cairo_line_to(cr, right, std::floor(yOf(db)) + 0.5);
        cairo_stroke(cr);

        int w = 0, h = 0;
        pango_layout_set_text(label, std::to_string(db).c_str(), -1);
        pango_layout_get_pixel_size(label, &w, &h);
        gdk_cairo_set_source_rgba(cr, &text);
        cairo_move_to(cr, left - 6 - w, yOf(db) - h / 2.0);
        pango_cairo_show_layout(cr, label);
    }
    g_object_unref(label);

    const dsp::Curve target(p.gains, p.interpolation);
    cairo_new_path(cr);
    for (int x = 0; x <= int(right - left); x++) {
        const double f = 20 * std::pow(1000.0, x / (right - left)); // 20 Hz .. 20 kHz
        const double db = std::clamp(p.eq ? target.at(f) : 0.0, -range, range);
        cairo_line_to(cr, left + x, yOf(db));
    }
    if (p.master && p.eq)
        gdk_cairo_set_source_rgba(cr, &accent);
    else
        cairo_set_source_rgba(cr, text.red, text.green, text.blue, 0.4);
    cairo_set_line_width(cr, 2);
    cairo_stroke(cr);
}

void Window::sliderMoved(int band)
{
    if (updating)
        return;
    client.setGain(band, std::round(gtk_range_get_value(GTK_RANGE(sliders[band])) * 10) / 10);
    refresh();
}

void Window::refresh()
{
    const Client::State &state = client.state();
    const dsp::Params &p = state.params;
    updating = true;

    std::vector<std::string> names;
    for (const Client::Preset &preset : state.presets)
        names.push_back(preset.name);
    if (names != listed) {
        listed = names;
        gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(presets));
        for (const std::string &name : names)
            gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(presets), name.c_str());
    }
    int active = -1;                         // custom settings: nothing selected
    for (int i = 0; i < int(names.size()); i++)
        if (names[i] == state.preset)
            active = i;
    gtk_combo_box_set_active(GTK_COMBO_BOX(presets), active);
    const Client::Preset *selected = client.preset(state.preset);
    gtk_widget_set_sensitive(removeButton, selected && selected->own);

    for (int i = 0; i < dsp::kBands; i++) {
        if (!held[i])
            gtk_range_set_value(GTK_RANGE(sliders[i]), p.gains[i]);
        gtk_label_set_text(GTK_LABEL(values[i]), decimal(p.gains[i]).c_str());
    }
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(master), p.master);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(eq), p.eq);
    gtk_combo_box_set_active(GTK_COMBO_BOX(filterType), p.filterType);
    gtk_combo_box_set_active(GTK_COMBO_BOX(interpolation), p.interpolation);
    gtk_widget_set_sensitive(interpolation, p.filterType == 0);
    // only touch a spin button whose value changed, so typing is not disturbed
    auto show = [](GtkWidget *spin, double v) {
        double lo = 0, hi = 0;
        gtk_spin_button_get_range(GTK_SPIN_BUTTON(spin), &lo, &hi);
        v = std::clamp(v, lo, hi);
        if (std::fabs(gtk_spin_button_get_value(GTK_SPIN_BUTTON(spin)) - v) > 0.05)
            gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), v);
    };
    show(postGain, p.postGain);
    show(threshold, p.limThreshold);
    show(release, p.limRelease);
    gtk_label_set_text(GTK_LABEL(status), state.status.c_str());
    gtk_widget_queue_draw(curve);
    updating = false;
}

void Window::showError(const std::string &message)
{
    if (!visible())
        return;
    GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(widget), GTK_DIALOG_MODAL,
                                               GTK_MESSAGE_WARNING, GTK_BUTTONS_OK, "%s",
                                               message.c_str());
    // no nested main loop: this is called while a message is being read
    g_signal_connect(dialog, "response", G_CALLBACK(gtk_widget_destroy), nullptr);
    gtk_widget_show(dialog);
}

bool Window::confirm(const std::string &question)
{
    GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(widget), GTK_DIALOG_MODAL,
                                               GTK_MESSAGE_QUESTION, GTK_BUTTONS_YES_NO, "%s",
                                               question.c_str());
    const bool yes = gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_YES;
    gtk_widget_destroy(dialog);
    return yes;
}

void Window::savePreset()
{
    GtkWidget *dialog = gtk_dialog_new_with_buttons("Save preset", GTK_WINDOW(widget),
                                                    GTK_DIALOG_MODAL, "_Cancel",
                                                    GTK_RESPONSE_CANCEL, "_Save",
                                                    GTK_RESPONSE_OK, nullptr);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_OK);
    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(content), 10);
    gtk_box_set_spacing(GTK_BOX(content), 6);
    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    gtk_container_add(GTK_CONTAINER(content), gtk_label_new("Preset name"));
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
    if (existing && existing->own && !confirm("Replace the preset \"" + name + "\"?"))
        return;
    client.savePreset(name);
}

void Window::deletePreset()
{
    const std::string name = client.state().preset;
    if (!name.empty() && confirm("Delete the preset \"" + name + "\"?"))
        client.deletePreset(name);
}

void Window::present()
{
    gtk_window_present(GTK_WINDOW(widget));
}
