// OpenDial for Linux: the window. GTK3 + Cairo/Pango, drawn exactly like the Windows window
// (whose layout and painting code this file shares - see linux/tools/gen_main.py): the VFD
// frequency, HD1-HD8, favorites, now playing with album art, and a right-hand pane with the
// signal details or the traffic/weather maps.
#include <gtk/gtk.h>
#include <csignal>
#include <pango/pangocairo.h>
#include <fontconfig/fontconfig.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "coverart.hpp"
#include "engine.hpp"
#include "imaging.hpp"
#include "radio.hpp"
#include "recorder.hpp"
#include "rtl-sdr.h"
extern "C" {
#include "nrsc5.h"
}
#include "sigtext.hpp"
#include "stations.hpp"
#include "store.hpp"
#include "util.hpp"
#include "windows.h"   // lxPath(): the shared code's paths as Linux paths

extern "C" void hidef_log_open(const char *path);
extern "C" int __android_log_print(int, const char *, const char *, ...);
#define ULOG(...) __android_log_print(4, "Window", __VA_ARGS__)

#ifndef HIDEF_VERSION
#define HIDEF_VERSION "2.1"
#endif

// The few Direct2D / DirectWrite names the shared painting code uses, on Cairo / Pango.
struct D2D1_RECT_F { float left, top, right, bottom; };
struct D2D1_POINT_2F { float x, y; };
namespace D2D1 {
inline D2D1_RECT_F RectF(float l, float t, float r, float b) { return D2D1_RECT_F{l, t, r, b}; }
inline D2D1_POINT_2F Point2F(float x, float y) { return D2D1_POINT_2F{x, y}; }
}
enum DWRITE_FONT_WEIGHT {
    DWRITE_FONT_WEIGHT_SEMI_LIGHT = 350, DWRITE_FONT_WEIGHT_NORMAL = 400,
    DWRITE_FONT_WEIGHT_SEMI_BOLD = 600, DWRITE_FONT_WEIGHT_BOLD = 700
};
typedef PangoFontDescription IDWriteTextFormat;

namespace {

// ------------------------------------------------------------------ colors (Android colors.xml)

