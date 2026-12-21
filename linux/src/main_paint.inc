
gboolean onFastTick(gpointer) { redraw(); return G_SOURCE_CONTINUE; }

void paint(cairo_t *cr, float W, float H) {
    app.cr = cr;
    app.hits.clear();
    int freqHz = running() ? app.radio->freqHz() : app.cfg.freqHz;
    app.compact = H < 680 || W < 960;

    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_paint(cr);
    updatePictures(freqHz);
    app.marqueeMoving = false;

    if (app.mapFull && running()) {
        drawMaps(D2D1::RectF(16, 16, W - 16, H - 12), 16, 16);
    } else {
        drawTopBar(W, freqHz);
        float top = 116;
        float split = std::floor(W * (app.compact ? 0.555f : 0.46f));
        float y = top;
        y += drawPrograms(16, split - 16, y);
        if (!bigArtShown()) y += drawPresets(16, split - 16, y, freqHz);
        drawNowPlaying(D2D1::RectF(16, y, split - 16, H - 16), freqHz);
        y = top;
        float rx = split + 16;
        setColor(C_TILE_EDGE, 0.25f);
        cairo_set_line_width(cr, 1);
        cairo_move_to(cr, split + 0.5, y);
        cairo_line_to(cr, split + 0.5, H - 16);
        cairo_stroke(cr);
        std::string headText = std::string("Signal details  ") + (app.cfg.detailsOpen ? "\xE2\x96\xB4" : "\xE2\x96\xBE");
        PangoFontDescription *hf = format(app.compact ? 17.0f : 19.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        float headW = textWidth(headText, hf) + 8;
        D2D1_RECT_F head = D2D1::RectF(rx, y, rx + headW, y + 40);
        text(headText, head, hf, C_TEXT, 0.9f, LEFT, false, true);
        addHit(head, H_DETAILS_HEAD);
        D2D1_RECT_F pane = D2D1::RectF(rx, y + 50, W - 16, H - 12);
        if (app.cfg.detailsOpen && app.compact) {
            drawSignalLine(D2D1::RectF(pane.left, pane.top - 6, pane.right, pane.top + 24), 15);
            drawDetails(D2D1::RectF(pane.left, pane.top + 32, pane.right, pane.bottom), freqHz);
        } else if (app.cfg.detailsOpen) drawDetails(pane, freqHz);
        else if (running()) drawMaps(pane, head.right + (app.compact ? 10 : 24), y);
        else text("The traffic and weather maps show here while the radio plays.", pane, format(16), C_DIM, 1, LEFT, true);
    }
    drawProgramStrip(W);
    if (!app.toast.empty() && nowMs() < app.toastUntilMs) {
        PangoFontDescription *tf = format(16);
        float tw = std::min(W - 64, 900.0f);
        float th = textHeight(app.toast, tf, tw - 32) + 24;
        D2D1_RECT_F box = D2D1::RectF((W - tw) / 2, H - th - 24, (W + tw) / 2, H - 24);
        fill(box, 0x2A2D2E, 0.97f, 12);
        stroke(box, C_TILE_EDGE, 0.5f, 12, 1);
        text(app.toast, D2D1::RectF(box.left + 16, box.top + 12, box.right - 16, box.bottom - 12), tf, C_TEXT, 1, LEFT, true);
    }
    app.cr = nullptr;
    // a scrolling line needs ~30 frames a second; the usual 200 ms tick is enough otherwise
    if (app.marqueeMoving != app.fastTimer) {
        app.fastTimer = app.marqueeMoving;
        if (app.fastTimer) app.fastTimerId = g_timeout_add(33, onFastTick, nullptr);
        else if (app.fastTimerId) { g_source_remove(app.fastTimerId); app.fastTimerId = 0; }
    }
}

// ------------------------------------------------------------------ dialogs

void message(const std::string &title, const std::string &text, GtkMessageType type = GTK_MESSAGE_INFO) {
    GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(app.window), GTK_DIALOG_MODAL, type, GTK_BUTTONS_OK, "%s", text.c_str());
    gtk_window_set_title(GTK_WINDOW(d), title.c_str());
    gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
}
bool ask(const std::string &title, const std::string &text, const char *yes = "_Yes", const char *no = "_No") {
    GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(app.window), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
                                          "%s", text.c_str());
    gtk_dialog_add_buttons(GTK_DIALOG(d), no, GTK_RESPONSE_NO, yes, GTK_RESPONSE_YES, nullptr);
    gtk_window_set_title(GTK_WINDOW(d), title.c_str());
    bool r = gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_YES;
    gtk_widget_destroy(d);
    return r;
}

// A one-line question: prompt, entry, OK. false = cancelled.
bool askLine(const char *title, const char *prompt, const char *okLabel, std::string &value,
             const std::function<bool(const std::string &)> &accept = nullptr) {
    GtkWidget *d = gtk_dialog_new_with_buttons(title, GTK_WINDOW(app.window), GTK_DIALOG_MODAL,
                                               "_Cancel", GTK_RESPONSE_CANCEL, okLabel, GTK_RESPONSE_OK, nullptr);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_OK);
    GtkWidget *box = gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    gtk_box_set_spacing(GTK_BOX(box), 8);
    GtkWidget *label = gtk_label_new(prompt);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 48);
    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(entry), value.c_str());
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    gtk_box_pack_start(GTK_BOX(box), label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), entry, FALSE, FALSE, 0);
    gtk_widget_show_all(d);
    bool ok = false;
    while (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK) {
        std::string v = gtk_entry_get_text(GTK_ENTRY(entry));
        if (accept && !accept(v)) continue;
        value = v;
        ok = true;
        break;
    }
    gtk_widget_destroy(d);
    return ok;
}

int tuneDialog() {
    std::string v = band::freqText(app.cfg.freqHz);
    int hz = -1;
    bool ok = askLine("Tune to", "FM in MHz (e.g. 101.1) or AM in kHz (e.g. 1260):", "_Tune", v, [&](const std::string &t) {
        hz = band::parseTyped(t);
        if (hz < 0) message("Tune to", "Enter FM 87.75\xE2\x80\x93" "107.9 MHz, or AM 530\xE2\x80\x93" "1700 kHz (10 kHz steps).");
        return hz >= 0;
    });
    return ok ? hz : -1;
}

std::string g_renameText;
bool renameDialog() {
    std::string v = g_renameText;
    if (!askLine("Rename favorite", "Your name for this favorite. Leave it empty to use the station's name.", "_Save", v))
        return false;
    g_renameText = trim(v);
    return true;
}

const int GAIN_STEPS[] = {0, 9, 14, 27, 37, 77, 87, 125, 144, 157, 166, 197, 207, 229, 254,
                          280, 297, 328, 338, 364, 372, 386, 402, 421, 434, 439, 445, 480, 496};
const int IQ_LIMITS[] = {30, 60, 120, 300, 900, 0};   // as on Android; 0 = no limit

struct SettingsUi {
    GtkWidget *device, *spyLabel, *spyAddr, *gain, *hdMode, *mismatch, *stereo, *amBw, *amDeemph;
    GtkWidget *blocked, *logos, *recWhat, *recLimit, *recFolder;
    GtkWidget *coverArt, *coverMb, *coverDays, *coverUsage;
    std::wstring folder;
    int spyIndex = 1;
};

GtkWidget *combo(const std::vector<std::string> &items, int sel) {
    GtkWidget *c = gtk_combo_box_text_new();
    for (const std::string &s : items) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c), s.c_str());
    gtk_combo_box_set_active(GTK_COMBO_BOX(c), sel);
    gtk_widget_set_hexpand(c, TRUE);
    return c;
}
int comboGet(GtkWidget *c) { return gtk_combo_box_get_active(GTK_COMBO_BOX(c)); }

void settingsCounts(SettingsUi &ui) {
    gtk_label_set_text(GTK_LABEL(ui.blocked), fmt("Blocked pictures: %d (right-click a picture to block it)", artblock::count()).c_str());
    int logos = (int)listFiles(localDir() + L"\\logos").size();
    gtk_label_set_text(GTK_LABEL(ui.logos), fmt("Saved station logos: %d", logos).c_str());
    std::pair<long long, int> cover = coverart::usage();
    gtk_label_set_text(GTK_LABEL(ui.coverUsage), fmt("Cover art cache: %.1f MB, %d pictures", cover.first / 1048576.0, cover.second).c_str());
}

// Cover art online: the cache limits offered in Settings (as on Windows).
static const int COVER_MB[] = {20, 50, 100, 250, 500};
static const int COVER_DAYS[] = {7, 30, 90, 365};
void spyRowShown(SettingsUi &ui) {
    bool on = comboGet(ui.device) == ui.spyIndex;
    gtk_widget_set_sensitive(ui.spyAddr, on);
    gtk_widget_set_sensitive(ui.spyLabel, on);
}
std::wstring shownFolder(const SettingsUi &ui) { return ui.folder.empty() ? recordings::defaultFolder() : ui.folder; }

GtkWidget *section(GtkWidget *grid, int &row, const char *title) {
    GtkWidget *l = gtk_label_new(nullptr);
    std::string m = std::string("<b>") + title + "</b>";
    gtk_label_set_markup(GTK_LABEL(l), m.c_str());
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    if (row > 0) gtk_widget_set_margin_top(l, 10);
    gtk_grid_attach(GTK_GRID(grid), l, 0, row++, 3, 1);
    return l;
}
GtkWidget *rowLabel(GtkWidget *grid, int row, const char *text) {
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_widget_set_margin_start(l, 12);
    gtk_grid_attach(GTK_GRID(grid), l, 0, row, 1, 1);
    return l;
}

void settingsDialog() {
    SettingsUi ui;
    GtkWidget *d = gtk_dialog_new_with_buttons("Settings", GTK_WINDOW(app.window), GTK_DIALOG_MODAL,
                                               "_Cancel", GTK_RESPONSE_CANCEL, "_OK", GTK_RESPONSE_OK, nullptr);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_OK);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(d));
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    gtk_container_set_border_width(GTK_CONTAINER(grid), 14);
    gtk_box_pack_start(GTK_BOX(area), grid, TRUE, TRUE, 0);
    int row = 0;

    section(grid, row, "Reception");
    std::vector<std::string> devs;
    int n = (int)rtlsdr_get_device_count();
    for (int i = 0; i < n; i++) devs.push_back(fmt("%d: ", i) + rtlsdr_get_device_name(i));
    if (n == 0) devs.push_back("0: (no RTL-SDR found)");
    ui.spyIndex = std::max(n, 1);
    devs.push_back("SpyServer on the network (Airspy HF+, R2, RTL-SDR)");
    rowLabel(grid, row, "Receiver:");
    ui.device = combo(devs, app.cfg.source == 1 ? ui.spyIndex : std::min(app.cfg.device, std::max(n - 1, 0)));
    gtk_grid_attach(GTK_GRID(grid), ui.device, 1, row++, 2, 1);
    ui.spyLabel = rowLabel(grid, row, "SpyServer:");
    ui.spyAddr = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(ui.spyAddr), app.cfg.spyAddr.c_str());
    gtk_entry_set_placeholder_text(GTK_ENTRY(ui.spyAddr), "e.g. 192.168.1.20 or 192.168.1.20:5555");
    gtk_grid_attach(GTK_GRID(grid), ui.spyAddr, 1, row++, 2, 1);
    std::vector<std::string> gains{"Auto (recommended)"};
    int gsel = 0;
    for (int i = 0; i < (int)(sizeof GAIN_STEPS / sizeof GAIN_STEPS[0]); i++) {
        gains.push_back(fmt("%.1f dB", GAIN_STEPS[i] / 10.0));
        if (GAIN_STEPS[i] == app.cfg.gainTenths) gsel = i + 1;
    }
    rowLabel(grid, row, "Tuner gain:");
    ui.gain = combo(gains, gsel);
    gtk_grid_attach(GTK_GRID(grid), ui.gain, 1, row++, 2, 1);
    GtkWidget *gainNote = gtk_label_new("Auto measures the signal when you tune and keeps adjusting while you listen.");
    gtk_label_set_xalign(GTK_LABEL(gainNote), 0);
    gtk_label_set_line_wrap(GTK_LABEL(gainNote), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(gainNote), 50);
    gtk_style_context_add_class(gtk_widget_get_style_context(gainNote), "dim-label");
    gtk_grid_attach(GTK_GRID(grid), gainNote, 1, row++, 2, 1);

    section(grid, row, "Audio");
    rowLabel(grid, row, "HD Radio:");
    ui.hdMode = combo({"Digital only (HD audio)", "Analog only (FM/AM audio)", "Auto: analog at once, HD when it's good"}, app.cfg.audioSource);
    gtk_grid_attach(GTK_GRID(grid), ui.hdMode, 1, row++, 2, 1);
    rowLabel(grid, row, "HD isn't the analog:");
    ui.mismatch = combo({"Play the HD anyway (like car radios)", "Stay on the analog"}, app.cfg.unmatchedPlaysHd ? 0 : 1);
    gtk_grid_attach(GTK_GRID(grid), ui.mismatch, 1, row++, 2, 1);
    rowLabel(grid, row, "Stereo:");
    ui.stereo = combo({"Auto: stereo, mono when noisy", "Always mono", "Always stereo"}, app.cfg.stereoMode);
    gtk_grid_attach(GTK_GRID(grid), ui.stereo, 1, row++, 2, 1);
    const int bws[] = {2500, 5000, 7500, 10000};
    int bsel = 1;
    std::vector<std::string> bwl;
    for (int i = 0; i < 4; i++) {
        bwl.push_back(fmt("%.1f kHz", bws[i] / 1000.0));
        if (bws[i] == app.cfg.amBandwidthHz) bsel = i;
    }
    rowLabel(grid, row, "AM audio:");
    ui.amBw = combo(bwl, bsel);
    gtk_grid_attach(GTK_GRID(grid), ui.amBw, 1, row++, 2, 1);
    ui.amDeemph = gtk_check_button_new_with_label("AM de-emphasis (NRSC-1)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.amDeemph), app.cfg.amDeemphasis);
    gtk_grid_attach(GTK_GRID(grid), ui.amDeemph, 1, row++, 2, 1);

    section(grid, row, "Pictures");
    ui.blocked = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(ui.blocked), 0);
    gtk_widget_set_margin_start(ui.blocked, 12);
    gtk_grid_attach(GTK_GRID(grid), ui.blocked, 0, row, 2, 1);
    GtkWidget *clearBlocked = gtk_button_new_with_label("Clear blocked pictures");
    gtk_grid_attach(GTK_GRID(grid), clearBlocked, 2, row++, 1, 1);
    ui.logos = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(ui.logos), 0);
    gtk_widget_set_margin_start(ui.logos, 12);
    gtk_grid_attach(GTK_GRID(grid), ui.logos, 0, row, 2, 1);
    GtkWidget *clearLogos = gtk_button_new_with_label("Clear saved logos");
    gtk_grid_attach(GTK_GRID(grid), clearLogos, 2, row++, 1, 1);
    ui.coverArt = gtk_check_button_new_with_label("Look up missing cover art online (iTunes, then MusicBrainz)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.coverArt), app.cfg.coverArt);
    gtk_widget_set_margin_start(ui.coverArt, 12);
    gtk_grid_attach(GTK_GRID(grid), ui.coverArt, 0, row++, 3, 1);
    std::vector<std::string> mbs, days;
    int msel = 1, dsel = 1;
    for (int i = 0; i < 5; i++) { mbs.push_back(fmt("%d MB", COVER_MB[i])); if (COVER_MB[i] == app.cfg.coverArtMb) msel = i; }
    for (int i = 0; i < 4; i++) {
        days.push_back(COVER_DAYS[i] == 365 ? std::string("1 year") : fmt("%d days", COVER_DAYS[i]));
        if (COVER_DAYS[i] == app.cfg.coverArtDays) dsel = i;
    }
    rowLabel(grid, row, "Cover art cache:");
    ui.coverMb = combo(mbs, msel);
    gtk_grid_attach(GTK_GRID(grid), ui.coverMb, 1, row++, 2, 1);
    rowLabel(grid, row, "Keep cover art for:");
    ui.coverDays = combo(days, dsel);
    gtk_grid_attach(GTK_GRID(grid), ui.coverDays, 1, row++, 2, 1);
    ui.coverUsage = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(ui.coverUsage), 0);
    gtk_widget_set_margin_start(ui.coverUsage, 12);
    gtk_grid_attach(GTK_GRID(grid), ui.coverUsage, 0, row, 2, 1);
    GtkWidget *clearCover = gtk_button_new_with_label("Clear cover art cache");
    gtk_grid_attach(GTK_GRID(grid), clearCover, 2, row++, 1, 1);
    settingsCounts(ui);

    section(grid, row, "Recording");
    rowLabel(grid, row, "Record button:");
    ui.recWhat = combo({"Audio (.m4a, about 1 MB a minute)", "IQ samples (.cu8, about 180 MB a minute)", "Audio and IQ"}, app.cfg.recWhat);
    gtk_grid_attach(GTK_GRID(grid), ui.recWhat, 1, row++, 2, 1);
    std::vector<std::string> lims;
    int lsel = 1;
    for (int i = 0; i < 6; i++) {
        lims.push_back(IQ_LIMITS[i] ? recordings::limitText(IQ_LIMITS[i]) : std::string("No limit"));
        if (IQ_LIMITS[i] == app.cfg.recIqLimitS) lsel = i;
    }
    rowLabel(grid, row, "IQ limit:");
    ui.recLimit = combo(lims, lsel);
    gtk_grid_attach(GTK_GRID(grid), ui.recLimit, 1, row++, 2, 1);
    ui.folder = app.cfg.recFolder;
    ui.recFolder = gtk_label_new(lxPath(shownFolder(ui)).c_str());
    gtk_label_set_xalign(GTK_LABEL(ui.recFolder), 0);
    gtk_label_set_ellipsize(GTK_LABEL(ui.recFolder), PANGO_ELLIPSIZE_MIDDLE);
    gtk_widget_set_margin_start(ui.recFolder, 12);
    gtk_grid_attach(GTK_GRID(grid), ui.recFolder, 0, row, 2, 1);
    GtkWidget *browse = gtk_button_new_with_label("Folder\xE2\x80\xA6");
    gtk_grid_attach(GTK_GRID(grid), browse, 2, row++, 1, 1);

    const char *ver = "";
    nrsc5_get_version(&ver);
    std::string about = "OpenDial " HIDEF_VERSION ": hybrid digital radio for RTL-SDR. github.com/ferrellsl/OpenDial. "
                        "Based on HiDef Radio by derek20la (Android). "
                        "nrsc5 " + std::string(ver) + ", FAAD2, FFTW, librtlsdr (RTL-SDR Blog), libusb, FFmpeg. GPL-3.0. "
                        "Maps \xC2\xA9 OpenStreetMap contributors (CC BY-SA). " + stations::info() + ".";
    GtkWidget *aboutL = gtk_label_new(about.c_str());
    gtk_label_set_xalign(GTK_LABEL(aboutL), 0);
    gtk_label_set_line_wrap(GTK_LABEL(aboutL), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(aboutL), 70);
    gtk_widget_set_margin_top(aboutL, 12);
    gtk_style_context_add_class(gtk_widget_get_style_context(aboutL), "dim-label");
    gtk_grid_attach(GTK_GRID(grid), aboutL, 0, row++, 3, 1);
    spyRowShown(ui);

    g_signal_connect(ui.device, "changed", G_CALLBACK(+[](GtkComboBox *, gpointer p) { spyRowShown(*(SettingsUi *)p); }), &ui);
    g_signal_connect(clearBlocked, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        if (ask("Clear blocked pictures", "Show all blocked pictures again?")) {
            artblock::clear();
            settingsCounts(*(SettingsUi *)p);
        }
    }), &ui);
    g_signal_connect(clearLogos, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        if (ask("Clear saved logos", "Delete the saved station logos? Stations send them again.")) {
            logocache::clear();
            settingsCounts(*(SettingsUi *)p);
        }
    }), &ui);
    g_signal_connect(clearCover, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        if (ask("Clear cover art cache", "Delete the cover art found online? It is looked up again when the songs play.")) {
            coverart::clear();
            settingsCounts(*(SettingsUi *)p);
        }
    }), &ui);
    g_signal_connect(browse, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        SettingsUi &u = *(SettingsUi *)p;
        GtkWidget *fc = gtk_file_chooser_dialog_new("Where should recordings go?", GTK_WINDOW(app.window),
                                                    GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, "_Cancel", GTK_RESPONSE_CANCEL,
                                                    "_Select", GTK_RESPONSE_ACCEPT, nullptr);
        std::wstring start = shownFolder(u);
        makeDirs(start);
        gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(fc), lxPath(start).c_str());
        if (gtk_dialog_run(GTK_DIALOG(fc)) == GTK_RESPONSE_ACCEPT) {
            gchar *f = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(fc));
            if (f) {
                u.folder = widen(f);
                gtk_label_set_text(GTK_LABEL(u.recFolder), f);
                g_free(f);
            }
        }
        gtk_widget_destroy(fc);
    }), &ui);

    gtk_widget_show_all(d);
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK) {
        Settings old = app.cfg;
        int g = comboGet(ui.gain);
        app.cfg.gainTenths = g <= 0 ? -1 : GAIN_STEPS[g - 1];
        int dev = std::max(comboGet(ui.device), 0);
        app.cfg.source = dev == ui.spyIndex ? 1 : 0;
        if (app.cfg.source == 0) app.cfg.device = dev;
        app.cfg.spyAddr = trim(gtk_entry_get_text(GTK_ENTRY(ui.spyAddr)));
        app.cfg.audioSource = std::max(comboGet(ui.hdMode), 0);
        app.cfg.unmatchedPlaysHd = comboGet(ui.mismatch) != 1;
        app.cfg.stereoMode = std::max(comboGet(ui.stereo), 0);
        app.cfg.amBandwidthHz = bws[std::min(std::max(comboGet(ui.amBw), 0), 3)];
        app.cfg.amDeemphasis = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.amDeemph));
        app.cfg.recWhat = std::max(comboGet(ui.recWhat), 0);
        app.cfg.recIqLimitS = IQ_LIMITS[std::min(std::max(comboGet(ui.recLimit), 0), 5)];
        app.cfg.recFolder = ui.folder;
        app.cfg.coverArt = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.coverArt));
        app.cfg.coverArtMb = COVER_MB[std::min(std::max(comboGet(ui.coverMb), 0), 4)];
        app.cfg.coverArtDays = COVER_DAYS[std::min(std::max(comboGet(ui.coverDays), 0), 3)];
        app.cfg.save();
        coverart::configure(app.cfg.coverArt, app.cfg.coverArtMb, app.cfg.coverArtDays);
        if (old.coverArtMb != app.cfg.coverArtMb || old.coverArtDays != app.cfg.coverArtDays) coverart::trimSoon();
        if (running()) {
            if (old.device != app.cfg.device || old.source != app.cfg.source ||
                (app.cfg.source == 1 && old.spyAddr != app.cfg.spyAddr)) {
                app.radio->stop();
                app.radio->start();
            } else {
                if (old.gainTenths != app.cfg.gainTenths) app.radio->applyGain();
                if (old.audioSource != app.cfg.audioSource || old.unmatchedPlaysHd != app.cfg.unmatchedPlaysHd ||
                    old.stereoMode != app.cfg.stereoMode || old.amBandwidthHz != app.cfg.amBandwidthHz ||
                    old.amDeemphasis != app.cfg.amDeemphasis)
                    app.radio->applyAudioSettings();
            }
        }
    }
    gtk_widget_destroy(d);
}

// ------------------------------------------------------------------ actions

