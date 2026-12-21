// Pictures on Linux: gdk-pixbuf decodes and scales (PNG, JPEG, GIF ... as the station sends them);
// libjpeg(-turbo) reads windows of the 24064 x 13824 base map without decoding all of it, and
// writes the traffic/weather JPEGs. Image pixels are 0xAARRGGBB, straight alpha.
#include "imaging.hpp"
#include "windows.h"
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <cstdio>
#include <cstring>
#include <jpeglib.h>
#include <setjmp.h>

namespace {
bool fromPixbuf(GdkPixbuf *pb, Image &out) {
    if (!pb) return false;
    int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
    int nc = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
    bool alpha = gdk_pixbuf_get_has_alpha(pb);
    const guchar *px = gdk_pixbuf_read_pixels(pb);
    out.w = w;
    out.h = h;
    out.px.assign((size_t)w * h, 0);
    for (int y = 0; y < h; y++) {
        const guchar *r = px + (size_t)y * rs;
        uint32_t *d = &out.px[(size_t)y * w];
        for (int x = 0; x < w; x++, r += nc)
            d[x] = ((uint32_t)(alpha ? r[3] : 255) << 24) | ((uint32_t)r[0] << 16) | ((uint32_t)r[1] << 8) | r[2];
    }
    return true;
}
GdkPixbuf *toPixbuf(const Image &in) {
    GdkPixbuf *pb = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, in.w, in.h);
    if (!pb) return nullptr;
    int rs = gdk_pixbuf_get_rowstride(pb);
    guchar *px = gdk_pixbuf_get_pixels(pb);
    for (int y = 0; y < in.h; y++) {
        guchar *r = px + (size_t)y * rs;
        const uint32_t *s = &in.px[(size_t)y * in.w];
        for (int x = 0; x < in.w; x++, r += 4) {
            uint32_t p = s[x];
            r[0] = (p >> 16) & 255; r[1] = (p >> 8) & 255; r[2] = p & 255; r[3] = p >> 24;
        }
    }
    return pb;
}
struct JErr { jpeg_error_mgr mgr; jmp_buf jump; };
void jerrExit(j_common_ptr c) { longjmp(reinterpret_cast<JErr *>(c->err)->jump, 1); }
}  // namespace

namespace img {
bool decode(const std::string &bytes, Image &out) {
    if (bytes.empty()) return false;
    GdkPixbufLoader *ld = gdk_pixbuf_loader_new();
    bool ok = gdk_pixbuf_loader_write(ld, (const guchar *)bytes.data(), bytes.size(), nullptr);
    ok = gdk_pixbuf_loader_close(ld, nullptr) && ok;
    if (ok) {
        GdkPixbuf *pb = gdk_pixbuf_loader_get_pixbuf(ld);
        if (pb) {
            GdkPixbuf *o = gdk_pixbuf_apply_embedded_orientation(pb);
            ok = fromPixbuf(o, out);
            g_object_unref(o);
        } else ok = false;
    }
    g_object_unref(ld);
    return ok && !out.empty();
}

bool size(const std::wstring &path, int &w, int &h) {
    return gdk_pixbuf_get_file_info(lxPath(path).c_str(), &w, &h) != nullptr;
}

bool decodeRegion(const std::wstring &path, int x, int y, int w, int h, Image &out) {
    if (w <= 0 || h <= 0) return false;
    FILE *f = fopen(lxPath(path).c_str(), "rb");
    if (!f) return false;
    jpeg_decompress_struct c;
    JErr err;
    c.err = jpeg_std_error(&err.mgr);
    err.mgr.error_exit = jerrExit;
    if (setjmp(err.jump)) { jpeg_destroy_decompress(&c); fclose(f); return false; }
    jpeg_create_decompress(&c);
    jpeg_stdio_src(&c, f);
    jpeg_read_header(&c, TRUE);
    c.out_color_space = JCS_RGB;
    jpeg_start_decompress(&c);
    int W = (int)c.output_width, H = (int)c.output_height;
    if (x < 0 || y < 0 || x + w > W || y + h > H) { jpeg_abort_decompress(&c); jpeg_destroy_decompress(&c); fclose(f); return false; }
    JDIMENSION cx = (JDIMENSION)x, cw = (JDIMENSION)w;
    jpeg_crop_scanline(&c, &cx, &cw);                  // cx may move left to an iMCU edge
    if (y > 0) jpeg_skip_scanlines(&c, (JDIMENSION)y);
    std::vector<unsigned char> row((size_t)cw * 3);
    out.w = w;
    out.h = h;
    out.px.assign((size_t)w * h, 0);
    int off = x - (int)cx;
    for (int r = 0; r < h; r++) {
        JSAMPROW rp = row.data();
        jpeg_read_scanlines(&c, &rp, 1);
        uint32_t *d = &out.px[(size_t)r * w];
        const unsigned char *s = row.data() + (size_t)off * 3;
        for (int i = 0; i < w; i++, s += 3) d[i] = 0xFF000000u | ((uint32_t)s[0] << 16) | ((uint32_t)s[1] << 8) | s[2];
    }
    jpeg_abort_decompress(&c);                        // the rows below are not needed
    jpeg_destroy_decompress(&c);
    fclose(f);
    return true;
}

Image scale(const Image &in, int w, int h) {
    Image out;
    if (in.empty() || w <= 0 || h <= 0) return out;
    if (in.w == w && in.h == h) return in;
    GdkPixbuf *pb = toPixbuf(in);
    if (!pb) return out;
    GdkPixbuf *s = gdk_pixbuf_scale_simple(pb, w, h, GDK_INTERP_HYPER);
    if (s) { fromPixbuf(s, out); g_object_unref(s); }
    g_object_unref(pb);
    return out;
}

bool encodeJpeg(const Image &in, int quality, std::string &out) {
    if (in.empty()) return false;
    jpeg_compress_struct c;
    JErr err;
    c.err = jpeg_std_error(&err.mgr);
    err.mgr.error_exit = jerrExit;
    unsigned char *mem = nullptr;
    unsigned long memSize = 0;
    if (setjmp(err.jump)) { jpeg_destroy_compress(&c); free(mem); return false; }
    jpeg_create_compress(&c);
    jpeg_mem_dest(&c, &mem, &memSize);
    c.image_width = (JDIMENSION)in.w;
    c.image_height = (JDIMENSION)in.h;
    c.input_components = 3;
    c.in_color_space = JCS_RGB;
    jpeg_set_defaults(&c);
    jpeg_set_quality(&c, quality, TRUE);
    jpeg_start_compress(&c, TRUE);
    std::vector<unsigned char> row((size_t)in.w * 3);
    while (c.next_scanline < c.image_height) {
        const uint32_t *s = &in.px[(size_t)c.next_scanline * in.w];
        for (int i = 0; i < in.w; i++) {
            row[i * 3] = (s[i] >> 16) & 255; row[i * 3 + 1] = (s[i] >> 8) & 255; row[i * 3 + 2] = s[i] & 255;
        }
        JSAMPROW rp = row.data();
        jpeg_write_scanlines(&c, &rp, 1);
    }
    jpeg_finish_compress(&c);
    jpeg_destroy_compress(&c);
    out.assign(reinterpret_cast<const char *>(mem), memSize);
    free(mem);
    return true;
}
}  // namespace img
