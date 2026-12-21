
// ------------------------------------------------------------------ menus

GtkWidget *menuItem(GtkWidget *menu, const char *label, bool enabled, GCallback cb, gpointer data) {
    GtkWidget *it = gtk_menu_item_new_with_label(label);
    gtk_widget_set_sensitive(it, enabled);
    if (cb) g_signal_connect(it, "activate", cb, data);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), it);
    return it;
}
void popup(GtkWidget *menu, GdkEvent *ev) {
    gtk_widget_show_all(menu);
    g_signal_connect(menu, "deactivate", G_CALLBACK(+[](GtkMenuShell *m, gpointer) {
        // destroyed once the chosen item has run
        g_idle_add([](gpointer w) -> gboolean { gtk_widget_destroy(GTK_WIDGET(w)); return G_SOURCE_REMOVE; }, m);
    }), nullptr);
    gtk_menu_attach_to_widget(GTK_MENU(menu), app.canvas, nullptr);
    gtk_menu_popup_at_pointer(GTK_MENU(menu), ev);
}

enum PresetCmd { P_LEFT = 1, P_RIGHT, P_RENAME, P_DELETE };
void presetCommand(int index, int cmd) {
    auto &ps = app.cfg.presets;
    if (index < 0 || index >= (int)ps.size()) return;
    if (cmd == P_LEFT && index > 0) std::swap(ps[index], ps[index - 1]);
    else if (cmd == P_RIGHT && index + 1 < (int)ps.size()) std::swap(ps[index], ps[index + 1]);
    else if (cmd == P_RENAME) {
        g_renameText = ps[index].name;
        if (renameDialog()) ps[index].name = g_renameText;
    } else if (cmd == P_DELETE) ps.erase(ps.begin() + index);
    app.cfg.save();
    redraw();
}
void presetMenu(int index, GdkEvent *ev) {
    GtkWidget *m = gtk_menu_new();
    auto add = [&](const char *label, bool enabled, int cmd) {
        GtkWidget *it = menuItem(m, label, enabled, nullptr, nullptr);
        g_object_set_data(G_OBJECT(it), "cmd", GINT_TO_POINTER(cmd));
        g_signal_connect(it, "activate", G_CALLBACK(+[](GtkMenuItem *i, gpointer idx) {
            int cmd = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(i), "cmd"));
            int index = GPOINTER_TO_INT(idx);
            // after the menu has closed (the rename dialog is modal)
            g_idle_add([](gpointer p) -> gboolean {
                int v = GPOINTER_TO_INT(p);
                presetCommand(v >> 8, v & 255);
                return G_SOURCE_REMOVE;
            }, GINT_TO_POINTER(index << 8 | cmd));
        }), GINT_TO_POINTER(index));
    };
    add("Move left", index > 0, P_LEFT);
    add("Move right", index + 1 < (int)app.cfg.presets.size(), P_RIGHT);
    add("Rename\xE2\x80\xA6", true, P_RENAME);
    gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new());
    add("Delete", true, P_DELETE);
    popup(m, ev);
}

void artMenu(GdkEvent *ev) {
    if (app.artBytes.empty()) return;          // only album art can be blocked, never the station logo
    GtkWidget *m = gtk_menu_new();
    menuItem(m, "Block this picture\xE2\x80\xA6", true, G_CALLBACK(+[](GtkMenuItem *, gpointer) {
        g_idle_add([](gpointer) -> gboolean {
            if (ask("Block this picture?", "It won't be shown again, even when the station sends it again. Settings can clear the list.",
                    "_Block", "_Cancel")) {
                artblock::block(app.artBytes);
                app.picturesKey.clear();
                redraw();
            }
            return G_SOURCE_REMOVE;
        }, nullptr);
    }), nullptr);
    popup(m, ev);
}

void toggleWindowFull() {
    if (app.winFull) gtk_window_unfullscreen(GTK_WINDOW(app.window));
    else gtk_window_fullscreen(GTK_WINDOW(app.window));
}

void saveWindow() {
    if (!app.winFull && !app.winMax) {
        int w = 0, h = 0, x = 0, y = 0;
        gtk_window_get_size(GTK_WINDOW(app.window), &w, &h);
        gtk_window_get_position(GTK_WINDOW(app.window), &x, &y);   // X11 only; Wayland places windows itself
        app.cfg.winW = w;
        app.cfg.winH = h;
        app.cfg.winX = x;
        app.cfg.winY = y;
    }
    app.cfg.winMax = app.winMax;
}

// ------------------------------------------------------------------ events

void selectProgramKey(int p) {
    if (!running()) return;
    for (const Program &pr : app.programs)
        if (pr.number == p) {
            app.radio->selectProgram(p);
            app.program = p;
            app.picturesKey.clear();
        }
}

gboolean onDraw(GtkWidget *w, cairo_t *cr, gpointer) {
    app.dpi = 96.0f * gtk_widget_get_scale_factor(w);
    paint(cr, (float)gtk_widget_get_allocated_width(w), (float)gtk_widget_get_allocated_height(w));
    return TRUE;
}

gboolean onTickTimer(gpointer) { onTick(); return G_SOURCE_CONTINUE; }

gboolean onPress(GtkWidget *, GdkEventButton *e, gpointer) {
    float x = (float)e->x, y = (float)e->y;
    const Hit *h = hitAt(x, y);
    if (e->button == 1 && e->type == GDK_2BUTTON_PRESS) {
        if (h && h->id == H_MAP) app.mapFull = !app.mapFull;
        else if (h && (h->id == H_NOW_IMAGE || h->id == H_MARQUEE)) {   // the big picture, or back
            app.cfg.bigArt = !app.cfg.bigArt;
            app.cfg.save();
        } else if (h) {
            Hit copy = *h;
            if (copy.id == H_TUNE_DOWN || copy.id == H_TUNE_UP) click(copy, 0, 0);   // a fast second click steps again
        }
        app.pressed.id = H_NONE;              // the release that follows is no click
        redraw();
        return TRUE;
    }
    if (e->button == 1 && e->type == GDK_BUTTON_PRESS) {
        if (app.programsOpen && !(h && (h->id == H_PROGRAM || h->id == H_HD_STRIP || h->id == H_HD_CHIP))) {
            app.programsOpen = false;
            app.pressed = Hit{{0, 0, 0, 0}, H_NONE, 0};
            redraw();
            return TRUE;
        }
        app.pressed = h ? *h : Hit{{0, 0, 0, 0}, H_NONE, 0};
        if (h && (h->id == H_VOLUME || h->id == H_SLIDER)) {
            app.dragging = true;
            click(*h, x, y);
        }
        return TRUE;
    }
    if (e->button == 3 && e->type == GDK_BUTTON_PRESS) {
        if (h && h->id == H_PRESET) presetMenu(h->arg, (GdkEvent *)e);
        else if (h && h->id == H_NOW_IMAGE) artMenu((GdkEvent *)e);
        redraw();
        return TRUE;
    }
    return FALSE;
}

gboolean onRelease(GtkWidget *, GdkEventButton *e, gpointer) {
    if (e->button != 1) return FALSE;
    float x = (float)e->x, y = (float)e->y;
    if (app.dragging) {
        app.dragging = false;
        app.pressed.id = H_NONE;
        return TRUE;
    }
    const Hit *h = hitAt(x, y);
    if (h && h->id == app.pressed.id && h->arg == app.pressed.arg && h->id != H_NONE) click(*h, x, y);
    app.pressed.id = H_NONE;
    return TRUE;
}

gboolean onMotion(GtkWidget *w, GdkEventMotion *e, gpointer) {
    float x = (float)e->x, y = (float)e->y;
    if (app.dragging) {
        if (app.pressed.id == H_VOLUME) setVolumeFromX(x, app.pressed.r);
        else if (app.pressed.id == H_SLIDER) setFrameFromX(x, app.pressed);
        redraw();
    }
    const Hit *h = hitAt(x, y);
    bool hand = h && h->id != H_DETAILS && h->id != H_MAP && h->id != H_HD_STRIP;
    if (hand != app.handCursor) {
        app.handCursor = hand;
        GdkCursor *c = hand ? gdk_cursor_new_from_name(gtk_widget_get_display(w), "pointer") : nullptr;
        gdk_window_set_cursor(gtk_widget_get_window(w), c);
        if (c) g_object_unref(c);
    }
    return TRUE;
}

gboolean onScroll(GtkWidget *, GdkEventScroll *e, gpointer) {
    int delta = 0;
    if (e->direction == GDK_SCROLL_UP) delta = 120;
    else if (e->direction == GDK_SCROLL_DOWN) delta = -120;
    else return FALSE;
    float x = (float)e->x, y = (float)e->y;
    const Hit *h = hitAt(x, y);
    if (h && (h->id == H_VFD || h->id == H_TUNE_DOWN || h->id == H_TUNE_UP)) step(delta > 0);
    else if (h && h->id == H_VOLUME) {
        int v = std::min(100, std::max(0, app.cfg.volume + (delta > 0 ? 5 : -5)));
        app.cfg.volume = v;
        if (app.radio) app.radio->setVolume(v);
    } else if (inside(app.detailsArea, x, y) && app.cfg.detailsOpen)
        app.detailsScroll = std::min(std::max(app.detailsScroll - delta / 2.0f, 0.0f), app.detailsMaxScroll);
    redraw();
    return TRUE;
}

gboolean onKey(GtkWidget *, GdkEventKey *e, gpointer) {
    if (e->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK)) return FALSE;
    switch (e->keyval) {
    case GDK_KEY_Left: case GDK_KEY_Down: step(false); break;
    case GDK_KEY_Right: case GDK_KEY_Up: step(true); break;
    case GDK_KEY_space: if (running()) app.radio->setPaused(!app.radio->paused()); break;
    case GDK_KEY_Escape:
        if (app.programsOpen) app.programsOpen = false;
        else if (app.mapFull) app.mapFull = false;
        else if (app.winFull) toggleWindowFull();
        break;
    case GDK_KEY_F11: toggleWindowFull(); break;
    case GDK_KEY_d: case GDK_KEY_D: app.cfg.detailsOpen = !app.cfg.detailsOpen; break;
    case GDK_KEY_f: case GDK_KEY_F: toggleFavorite(); break;
    case GDK_KEY_r: case GDK_KEY_R: toggleRecording(); break;
    case GDK_KEY_t: case GDK_KEY_T: {
        int hz = tuneDialog();
        if (hz > 0) tuneTo(hz);
        break;
    }
    default:
        if (e->keyval >= GDK_KEY_1 && e->keyval <= GDK_KEY_8) selectProgramKey((int)(e->keyval - GDK_KEY_1));
        else if (e->keyval >= GDK_KEY_KP_1 && e->keyval <= GDK_KEY_KP_8) selectProgramKey((int)(e->keyval - GDK_KEY_KP_1));
        else return FALSE;
    }
    redraw();
    return TRUE;
}

gboolean onWindowState(GtkWidget *, GdkEventWindowState *e, gpointer) {
    app.winMax = (e->new_window_state & GDK_WINDOW_STATE_MAXIMIZED) != 0;
    app.winFull = (e->new_window_state & GDK_WINDOW_STATE_FULLSCREEN) != 0;
    return FALSE;
}

gboolean onDelete(GtkWidget *, GdkEvent *, gpointer) {
    saveWindow();
    app.cfg.save();
    if (app.tickId) { g_source_remove(app.tickId); app.tickId = 0; }
    if (app.fastTimerId) { g_source_remove(app.fastTimerId); app.fastTimerId = 0; }
    if (app.radio) app.radio->stop();
    app.radio.reset();
    return FALSE;                              // the window closes, the application ends
}

void activate(GtkApplication *gapp, gpointer) {
    if (app.window) {                          // one dongle, one radio: a second start shows this one
        gtk_window_present(GTK_WINDOW(app.window));
        return;
    }
    makeDirs(localDir());
    hidef_log_open(lxPath(localDir() + L"\\opendial.log").c_str());
    g_object_set(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", TRUE, nullptr);
    loadVfdFont();
    app.cfg.load();
    coverart::setAppVersion(HIDEF_VERSION);
    coverart::configure(app.cfg.coverArt, app.cfg.coverArtMb, app.cfg.coverArtDays);
    app.program = app.cfg.program;
    app.radarPlaying = false;

    app.window = gtk_application_window_new(gapp);
    gtk_window_set_title(GTK_WINDOW(app.window), "OpenDial");
    std::string icon = lxPath(dataDir() + L"\\opendial.png");
    gtk_window_set_icon_from_file(GTK_WINDOW(app.window), icon.c_str(), nullptr);
    gtk_window_set_icon_name(GTK_WINDOW(app.window), "opendial");
    GdkGeometry geo{};
    geo.min_width = 760;
    geo.min_height = 460;
    gtk_window_set_geometry_hints(GTK_WINDOW(app.window), nullptr, &geo, GDK_HINT_MIN_SIZE);
    if (app.cfg.winX < 0 || app.cfg.winY < 0) gtk_window_set_default_size(GTK_WINDOW(app.window), 1280, 820);
    else {
        gtk_window_set_default_size(GTK_WINDOW(app.window), std::max(app.cfg.winW, 760), std::max(app.cfg.winH, 460));
        gtk_window_move(GTK_WINDOW(app.window), app.cfg.winX, app.cfg.winY);
    }
    if (app.cfg.winMax) gtk_window_maximize(GTK_WINDOW(app.window));

    app.canvas = gtk_drawing_area_new();
    gtk_widget_set_can_focus(app.canvas, TRUE);
    gtk_widget_add_events(app.canvas, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK |
                                          GDK_SCROLL_MASK | GDK_KEY_PRESS_MASK);
    gtk_container_add(GTK_CONTAINER(app.window), app.canvas);
    g_signal_connect(app.canvas, "draw", G_CALLBACK(onDraw), nullptr);
    g_signal_connect(app.canvas, "button-press-event", G_CALLBACK(onPress), nullptr);
    g_signal_connect(app.canvas, "button-release-event", G_CALLBACK(onRelease), nullptr);
    g_signal_connect(app.canvas, "motion-notify-event", G_CALLBACK(onMotion), nullptr);
    g_signal_connect(app.canvas, "scroll-event", G_CALLBACK(onScroll), nullptr);
    g_signal_connect(app.window, "key-press-event", G_CALLBACK(onKey), nullptr);
    g_signal_connect(app.window, "window-state-event", G_CALLBACK(onWindowState), nullptr);
    g_signal_connect(app.window, "delete-event", G_CALLBACK(onDelete), nullptr);
    gtk_widget_show_all(app.window);
    gtk_widget_grab_focus(app.canvas);

    app.radio.reset(new Radio(app.cfg));
    app.radio->start();                        // like the Android app with the dongle plugged in
    app.tickId = g_timeout_add(200, onTickTimer, nullptr);
}

}  // namespace

int main(int argc, char **argv) {
    // The engine's rtl_tcp and SpyServer sockets must not end the program when a server goes away.
    signal(SIGPIPE, SIG_IGN);
    GtkApplication *gapp = gtk_application_new("io.github.ferrellsl.OpenDial", G_APPLICATION_FLAGS_NONE);
    app.gapp = gapp;
    g_signal_connect(gapp, "activate", G_CALLBACK(activate), nullptr);
    int r = g_application_run(G_APPLICATION(gapp), argc, argv);
    g_object_unref(gapp);
    for (auto &kv : app.formats) pango_font_description_free(kv.second);
    return r;
}
