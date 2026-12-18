
// A Cairo picture made from decoded pixels, remembered by what it was made from.
struct Pic {
    std::string key;
    cairo_surface_t *bmp = nullptr;
    float w = 0, h = 0;
    void reset() {
        if (bmp) cairo_surface_destroy(bmp);
        bmp = nullptr;
        key.clear();
        w = h = 0;
    }
};

// ------------------------------------------------------------------ the app

struct App {
    GtkApplication *gapp = nullptr;
    GtkWidget *window = nullptr, *canvas = nullptr;
    cairo_t *cr = nullptr;                 // while painting
    float dpi = 96;
    std::string uiFamily = "Ubuntu, Noto Sans, Cantarell, DejaVu Sans, Sans";
    std::string vfdFamily = "Monospace";
    std::map<std::string, PangoFontDescription *> formats;

    Settings cfg;
    std::unique_ptr<Radio> radio;
    std::vector<Hit> hits;
    Hit pressed{{0, 0, 0, 0}, H_NONE, 0};
    bool dragging = false;

    sigtext::Weak weak;
    Sig shown;
    std::vector<Program> programs;
    int program = 0;
    std::string picturesKey;
    std::string artBytes, logoBytes;
    Pic nowPic, smallLogo, trafficPic;
    std::map<std::string, Pic> radarPics;
    std::map<std::string, Pic> presetPics;
    long long trafficTimeMs = 0;
    int mapGen = -1;

    bool compact = false;
    bool mapFull = false;
    std::string marqueeText;
    long long marqueeStartMs = 0;
    bool marqueeMoving = false;
    bool fastTimer = false;
    guint fastTimerId = 0, tickId = 0;
    bool programsOpen = false;
    long long programsCloseMs = 0;
    D2D1_RECT_F hdChip{};
    int radarFrame = 0;
    bool radarPlaying = false;
    long long radarNextMs = 0;
    float detailsScroll = 0, detailsMaxScroll = 0;
    D2D1_RECT_F detailsArea{};
    bool winFull = false;
    bool winMax = false;
    std::string toast;
    long long toastUntilMs = 0;
    long long lastSaveMs = 0;
    bool handCursor = false;
};
App app;

void redraw() { if (app.canvas) gtk_widget_queue_draw(app.canvas); }

// ------------------------------------------------------------------ Cairo / Pango helpers

PangoFontDescription *format(float size, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL, bool vfd = false) {
    std::string key = std::to_string((int)(size * 10)) + "/" + std::to_string((int)weight) + (vfd ? "/v" : "");
    auto it = app.formats.find(key);
    if (it != app.formats.end()) return it->second;
    PangoFontDescription *f = pango_font_description_new();
    pango_font_description_set_family(f, vfd ? app.vfdFamily.c_str() : app.uiFamily.c_str());
    pango_font_description_set_weight(f, (PangoWeight)weight);
    pango_font_description_set_absolute_size(f, std::max(size, 1.0f) * PANGO_SCALE);   // DIPs, like DirectWrite
    app.formats[key] = f;
    return f;
}

void setColor(uint32_t c, float a = 1.0f) {
    cairo_set_source_rgba(app.cr, ((c >> 16) & 255) / 255.0, ((c >> 8) & 255) / 255.0, (c & 255) / 255.0, a);
}

void roundRect(const D2D1_RECT_F &r, float radius) {
    float w = r.right - r.left, h = r.bottom - r.top;
    radius = std::min(radius, std::min(w, h) / 2);
    if (radius <= 0) { cairo_rectangle(app.cr, r.left, r.top, w, h); return; }
    cairo_new_sub_path(app.cr);
    cairo_arc(app.cr, r.right - radius, r.top + radius, radius, -M_PI / 2, 0);
    cairo_arc(app.cr, r.right - radius, r.bottom - radius, radius, 0, M_PI / 2);
    cairo_arc(app.cr, r.left + radius, r.bottom - radius, radius, M_PI / 2, M_PI);
    cairo_arc(app.cr, r.left + radius, r.top + radius, radius, M_PI, 3 * M_PI / 2);
    cairo_close_path(app.cr);
}

void fill(const D2D1_RECT_F &r, uint32_t c, float a = 1.0f, float radius = 0) {
    setColor(c, a);
    roundRect(r, radius);
    cairo_fill(app.cr);
}
void stroke(const D2D1_RECT_F &r, uint32_t c, float a, float radius, float width) {
    setColor(c, a);
    roundRect(r, radius);
    cairo_set_line_width(app.cr, width);
    cairo_stroke(app.cr);
}
void fillCircle(float x, float y, float radius) {     // in the color setColor() chose
    cairo_new_sub_path(app.cr);
    cairo_arc(app.cr, x, y, radius, 0, 2 * M_PI);
    cairo_fill(app.cr);
}
void clipPush(const D2D1_RECT_F &r) {
    cairo_save(app.cr);
    cairo_rectangle(app.cr, r.left, r.top, r.right - r.left, r.bottom - r.top);
    cairo_clip(app.cr);
}
void clipPop() { cairo_restore(app.cr); }

enum Align { LEFT, CENTER, RIGHT };

// Text is measured on a scratch surface when nothing is being painted.
cairo_t *measureCr() {
    static cairo_t *cr = nullptr;
    if (!cr) {
        cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
        cr = cairo_create(s);
        cairo_surface_destroy(s);
    }
    return cr;
}

PangoLayout *layout(const std::string &text, PangoFontDescription *f, float w, Align align, bool wrap) {
    PangoLayout *l = pango_cairo_create_layout(app.cr ? app.cr : measureCr());
    pango_layout_set_font_description(l, f);
    pango_layout_set_text(l, text.c_str(), -1);
    pango_layout_set_width(l, (int)(std::max(w, 1.0f) * PANGO_SCALE));
    pango_layout_set_alignment(l, align == CENTER ? PANGO_ALIGN_CENTER : align == RIGHT ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT);
    if (wrap) pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
    else {                                 // a line that doesn't fit ends in "..."
        pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
        pango_layout_set_single_paragraph_mode(l, TRUE);
    }
    return l;
}

// Draws text; returns its height. vcenter: centered in the rectangle's height.
float text(const std::string &s, const D2D1_RECT_F &r, PangoFontDescription *f, uint32_t c, float a = 1.0f,
           Align align = LEFT, bool wrap = false, bool vcenter = false) {
    if (s.empty() || !app.cr) return 0;
    PangoLayout *l = layout(s, f, r.right - r.left, align, wrap);
    PangoRectangle ink, logical;
    pango_layout_get_extents(l, &ink, &logical);
    float h = (float)logical.height / PANGO_SCALE;
    float y = r.top + (vcenter ? ((r.bottom - r.top) - h) / 2 : 0);
    clipPush(r);
    setColor(c, a);
    cairo_move_to(app.cr, r.left, y);
    pango_cairo_show_layout(app.cr, l);
    clipPop();
    g_object_unref(l);
    return h;
}
float textHeight(const std::string &s, PangoFontDescription *f, float w) {
    PangoLayout *l = layout(s.empty() ? " " : s, f, w, LEFT, true);
    int pw = 0, ph = 0;
    pango_layout_get_size(l, &pw, &ph);
    g_object_unref(l);
    return (float)ph / PANGO_SCALE;
}
float textWidth(const std::string &s, PangoFontDescription *f) {
    PangoLayout *l = pango_cairo_create_layout(app.cr ? app.cr : measureCr());
    pango_layout_set_font_description(l, f);
    pango_layout_set_text(l, s.c_str(), -1);
    PangoRectangle ink, logical;
    pango_layout_get_extents(l, &ink, &logical);
    g_object_unref(l);
    return (float)logical.width / PANGO_SCALE;
}

void addHit(const D2D1_RECT_F &r, HitId id, int arg = 0) { app.hits.push_back(Hit{r, id, arg}); }

void button(const D2D1_RECT_F &r, const std::string &label, HitId id, int arg = 0, float size = 20,
            uint32_t bg = C_BUTTON, uint32_t fg = C_BUTTON_TEXT, float bgAlpha = 1.0f) {
    fill(r, bg, bgAlpha, 12);
    text(label, r, format(size, DWRITE_FONT_WEIGHT_SEMI_BOLD), fg, 1.0f, CENTER, false, true);
    addHit(r, id, arg);
}

// Pixels -> a Cairo picture (premultiplied alpha, 0xAARRGGBB in native byte order).
bool makePic(Pic &p, const Image &im, const std::string &key) {
    p.reset();
    if (im.empty()) return false;
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, im.w, im.h);
    if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return false; }
    cairo_surface_flush(s);
    unsigned char *data = cairo_image_surface_get_data(s);
    int stride = cairo_image_surface_get_stride(s);
    for (int y = 0; y < im.h; y++) {
        uint32_t *d = reinterpret_cast<uint32_t *>(data + (size_t)y * stride);
        const uint32_t *src = &im.px[(size_t)y * im.w];
        for (int x = 0; x < im.w; x++) {
            uint32_t v = src[x], a = v >> 24;
            d[x] = a == 255 ? v : a << 24 | ((((v >> 16) & 255) * a / 255) << 16) | ((((v >> 8) & 255) * a / 255) << 8) | ((v & 255) * a / 255);
        }
    }
    cairo_surface_mark_dirty(s);
    p.bmp = s;
    p.key = key;
    p.w = (float)im.w;
    p.h = (float)im.h;
    return true;
}
bool makePic(Pic &p, const std::string &bytes, const std::string &key) {
    Image im;
    if (bytes.empty() || !img::decode(bytes, im)) { p.reset(); p.key = key; return false; }
    if (im.w > 1200 || im.h > 1200) {    // album art can be big; nothing on screen needs more than 1200 px
        float s = 1200.0f / std::max(im.w, im.h);
        im = img::scale(im, std::max(1, (int)(im.w * s)), std::max(1, (int)(im.h * s)));
    }
    return makePic(p, im, key);
}

// Draws a picture fitted into r (kept in proportion, centered); returns where it went.
D2D1_RECT_F drawFit(const Pic &p, const D2D1_RECT_F &r) {
    if (!p.bmp || p.w <= 0 || p.h <= 0) return D2D1::RectF(0, 0, 0, 0);
    float rw = r.right - r.left, rh = r.bottom - r.top;
    float s = std::min(rw / p.w, rh / p.h);
    float w = p.w * s, h = p.h * s;
    D2D1_RECT_F d = D2D1::RectF(r.left + (rw - w) / 2, r.top + (rh - h) / 2, r.left + (rw - w) / 2 + w, r.top + (rh - h) / 2 + h);
    cairo_save(app.cr);
    cairo_translate(app.cr, d.left, d.top);
    cairo_scale(app.cr, s, s);
    cairo_set_source_surface(app.cr, p.bmp, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(app.cr), s < 1 ? CAIRO_FILTER_GOOD : CAIRO_FILTER_BILINEAR);
    cairo_rectangle(app.cr, 0, 0, p.w, p.h);
    cairo_fill(app.cr);
    cairo_restore(app.cr);
    return d;
}

// The DSEG7 font (the VFD digits) from data/fonts, without installing it.
void loadVfdFont() {
    std::string path = lxPath(dataDir() + L"\\fonts\\DSEG7Classic-Bold.ttf");
    if (!FcConfigAppFontAddFile(FcConfigGetCurrent(), (const FcChar8 *)path.c_str())) {
        ULOG("VFD font not loaded: %s", path.c_str());
        return;
    }
    app.vfdFamily = "DSEG7 Classic";
}

