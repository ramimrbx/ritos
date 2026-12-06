// SPDX-License-Identifier: GPL-2.0-only
#include <kernel/framebuffer.h>
#include <kernel/palette.h>
#include <kernel/string.h>
#include <font_8x16.h>
#include <system_font.h>
#include <bengali_font.h>

extern void* kmalloc(size_t size);
extern void  kfree(void* p);

/* ─── State ──────────────────────────────────────────────────────────── */
static uint32_t* g_fb    = 0;
static uint32_t* g_back  = 0;
static int       g_w     = 0;
static int       g_h     = 0;
static uint32_t  g_pitch = 0;
static int       g_bpp   = 0;
static int       g_ready = 0;

/* Display scaling: everything is drawn at the logical size g_w x g_h; the
 * screen itself is g_phys_w x g_phys_h, and copies to video memory are
 * scaled by g_scale percent. */
static int       g_phys_w = 0, g_phys_h = 0;
static int       g_scale  = 100;

/* Page flipping (when the port's display controller supports it): the
 * back buffer is copied to the hidden VRAM page and the scanout origin
 * flips to it atomically, so a frame can never be seen half-painted. */
typedef struct { int x0, y0, x1, y1, valid; } fbrect_t;
static int      g_flip = 0;       /* >=2 VRAM pages available        */
static int      g_page = 0;       /* page currently being scanned out */
static fbrect_t g_stale[2];       /* per-page region older than g_back */

/* Dirty bounding box: the only region fb_flush copies to video memory.
 * Every primitive unions its footprint into it. Cheap to maintain and
 * makes cursor-only frames ~1000x less memory traffic at 1080p. */
static int g_dx0, g_dy0, g_dx1, g_dy1;   /* inclusive-exclusive */
static int g_dirty = 0;

/* Drawing target: the screen back buffer, or a window surface */
static int       g_target_active = 0;
static uint32_t* g_screen_back = 0;
static int       g_screen_w = 0, g_screen_h = 0;
static int       g_saved_dirty, g_saved_dx0, g_saved_dy0, g_saved_dx1, g_saved_dy1;
static int       g_origin_x = 0, g_origin_y = 0;

/* Compositor clip (screen coordinates, exclusive end) */
static int g_clip_on = 0;
static int g_cx0, g_cy0, g_cx1, g_cy1;

static void clip_span(int* x1, int* y1, int* x2, int* y2) {
    if (!g_clip_on) return;
    if (*x1 < g_cx0) *x1 = g_cx0;
    if (*y1 < g_cy0) *y1 = g_cy0;
    if (*x2 > g_cx1) *x2 = g_cx1;
    if (*y2 > g_cy1) *y2 = g_cy1;
}

static void mark(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > g_w) x1 = g_w;
    if (y1 > g_h) y1 = g_h;
    if (x >= x1 || y >= y1) return;
    if (!g_dirty) {
        g_dx0 = x; g_dy0 = y; g_dx1 = x1; g_dy1 = y1;
        g_dirty = 1;
    } else {
        if (x  < g_dx0) g_dx0 = x;
        if (y  < g_dy0) g_dy0 = y;
        if (x1 > g_dx1) g_dx1 = x1;
        if (y1 > g_dy1) g_dy1 = y1;
    }
}

static void rect_union(fbrect_t* r, int x0, int y0, int x1, int y1) {
    if (!r->valid) {
        r->x0 = x0; r->y0 = y0; r->x1 = x1; r->y1 = y1; r->valid = 1;
        return;
    }
    if (x0 < r->x0) r->x0 = x0;
    if (y0 < r->y0) r->y0 = y0;
    if (x1 > r->x1) r->x1 = x1;
    if (y1 > r->y1) r->y1 = y1;
}

/* VGA palette, remapped to the modern RitOS theme */
const uint32_t g_vga_palette[16] = RITOS_PALETTE_INIT;

/* ─── Weak display-controller hooks (overridden by the port driver) ──── */
int __attribute__((weak)) fb_hw_flip_setup(uint64_t phys_addr, int w, int h,
                                           int bpp, uint32_t* pitch_io) {
    (void)phys_addr; (void)w; (void)h; (void)bpp; (void)pitch_io;
    return 0;
}
void __attribute__((weak)) fb_hw_flip(int y_offset) { (void)y_offset; }
int __attribute__((weak)) fb_hw_set_mode(uint32_t want_w, uint32_t want_h, uint32_t* w,
                                         uint32_t* h, uint32_t* pitch, uint8_t* bpp) {
    (void)want_w; (void)want_h; (void)w; (void)h; (void)pitch; (void)bpp;
    return 0;
}

/* ─── Init ───────────────────────────────────────────────────────────── */
void fb_init(uint64_t phys_addr, uint32_t pitch, uint32_t width, uint32_t height, uint8_t bpp) {
    if (bpp != 32 && bpp != 24) return;
    if (width == 0 || height == 0) return;
    if (phys_addr + (uint64_t)pitch * height > 0xFFFFFFFFull) return; /* unreachable on i386 */
    g_fb    = (uint32_t*)(uint32_t)phys_addr;
    g_pitch = pitch;
    g_w     = (int)width;
    g_h     = (int)height;
    g_phys_w = g_w;
    g_phys_h = g_h;
    g_scale  = 100;
    g_bpp   = bpp;
    size_t sz = (size_t)width * height * 4;
    g_back  = (uint32_t*)kmalloc(sz);
    if (!g_back) return;
    for (size_t i = 0; i < (size_t)width * height; i++) g_back[i] = 0xFF000000u;

    /* Ask the port's display controller for VRAM pages to flip between */
    if (bpp == 32 &&
        fb_hw_flip_setup(phys_addr, g_w, g_h, bpp, &g_pitch) >= 2) {
        g_flip = 1;
        g_page = 0;
        g_stale[0] = (fbrect_t){0, 0, g_w, g_h, 1};
        g_stale[1] = (fbrect_t){0, 0, g_w, g_h, 1};
    }

    g_ready = 1;
    mark(0, 0, g_w, g_h);
}

int fb_is_available(void) { return g_ready; }
int fb_get_width(void)    { return g_w; }
int fb_get_height(void)   { return g_h; }

/* ─── Internal back-buffer helpers ──────────────────────────────────── */
static inline int clipped_out(int x, int y) {
    return g_clip_on && (x < g_cx0 || x >= g_cx1 || y < g_cy0 || y >= g_cy1);
}

static inline void bp(int x, int y, uint32_t c) {
    if (clipped_out(x, y)) return;
    if ((unsigned)x < (unsigned)g_w && (unsigned)y < (unsigned)g_h)
        g_back[y * g_w + x] = c;
}

static inline void bp_blend(int x, int y, uint32_t c) {
    if (clipped_out(x, y)) return;
    if ((unsigned)x < (unsigned)g_w && (unsigned)y < (unsigned)g_h) {
        uint32_t* p = &g_back[y * g_w + x];
        *p = fb_blend_pixel(*p, c);
    }
}

/* Integer square root (32-bit), used for AA edge coverage */
static uint32_t isqrt32(uint32_t v) {
    uint32_t r = 0, bit = 1u << 30;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; }
        else r >>= 1;
        bit >>= 2;
    }
    return r;
}

/* ─── Primitives ─────────────────────────────────────────────────────── */
void fb_set_pixel(int x, int y, uint32_t argb) {
    if (!g_ready) return;
    bp(x, y, argb | 0xFF000000u);
    mark(x, y, 1, 1);
}

void fb_fill_rect(int x, int y, int w, int h, uint32_t argb) {
    if (!g_ready) return;
    uint32_t c = argb | 0xFF000000u;
    int x1 = x < 0 ? 0 : x;
    int y1 = y < 0 ? 0 : y;
    int x2 = x + w; if (x2 > g_w) x2 = g_w;
    int y2 = y + h; if (y2 > g_h) y2 = g_h;
    clip_span(&x1, &y1, &x2, &y2);
    for (int py = y1; py < y2; py++) {
        uint32_t* row = g_back + py * g_w;
        for (int px = x1; px < x2; px++) row[px] = c;
    }
    mark(x, y, w, h);
}

void fb_fill_rect_blend(int x, int y, int w, int h, uint32_t argb) {
    if (!g_ready) return;
    uint8_t a = (argb >> 24) & 0xFF;
    if (a == 255) { fb_fill_rect(x, y, w, h, argb); return; }
    if (a == 0) return;
    int x1 = x < 0 ? 0 : x, y1 = y < 0 ? 0 : y;
    int x2 = x+w; if (x2 > g_w) x2 = g_w;
    int y2 = y+h; if (y2 > g_h) y2 = g_h;
    clip_span(&x1, &y1, &x2, &y2);
    for (int py = y1; py < y2; py++) {
        uint32_t* row = g_back + py * g_w;
        for (int px = x1; px < x2; px++)
            row[px] = fb_blend_pixel(row[px], argb);
    }
    mark(x, y, w, h);
}

void fb_blit_argb(const uint32_t* src, int x, int y, int w, int h) {
    if (!g_ready || !src) return;
    for (int sy = 0; sy < h; sy++) {
        int dy = y + sy;
        if (dy < 0 || dy >= g_h) continue;
        for (int sx = 0; sx < w; sx++) {
            int dx = x + sx;
            if (dx < 0 || dx >= g_w || clipped_out(dx, dy)) continue;
            uint32_t p = src[sy * w + sx];
            uint8_t pa = (p >> 24) & 0xFF;
            if (pa == 0) continue;
            g_back[dy * g_w + dx] = (pa == 255) ? (p | 0xFF000000u) : fb_blend_pixel(g_back[dy * g_w + dx], p);
        }
    }
    mark(x, y, w, h);
}

/* Bilinear sample from an ARGB source at 16.16 fixed-point coordinates */
static uint32_t bilinear(const uint32_t* src, int sw, int sh,
                         uint32_t fx, uint32_t fy) {
    int x0 = (int)(fx >> 16), y0 = (int)(fy >> 16);
    if (x0 >= sw - 1) x0 = sw - 2;
    if (x0 < 0) x0 = 0;
    if (y0 >= sh - 1) y0 = sh - 2;
    if (y0 < 0) y0 = 0;
    uint32_t u = (fx >> 8) & 0xFF, v = (fy >> 8) & 0xFF;
    const uint32_t* r0 = src + y0 * sw + x0;
    const uint32_t* r1 = (sh > 1) ? r0 + sw : r0;
    uint32_t p00 = r0[0], p01 = (sw > 1) ? r0[1] : r0[0];
    uint32_t p10 = r1[0], p11 = (sw > 1) ? r1[1] : r1[0];
    uint32_t w00 = (256 - u) * (256 - v) >> 8, w01 = u * (256 - v) >> 8;
    uint32_t w10 = (256 - u) * v >> 8,         w11 = u * v >> 8;
    uint32_t out = 0;
    for (int sh8 = 0; sh8 < 32; sh8 += 8) {
        uint32_t c = ((p00 >> sh8 & 0xFF) * w00 + (p01 >> sh8 & 0xFF) * w01 +
                      (p10 >> sh8 & 0xFF) * w10 + (p11 >> sh8 & 0xFF) * w11) >> 8;
        out |= (c & 0xFF) << sh8;
    }
    return out;
}

void fb_blit_argb_scaled(const uint32_t* src, int sw, int sh,
                         int dx, int dy, int dw, int dh) {
    if (!g_ready || !src || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return;
    /* Edge-to-edge sampling so the first/last texels land on the borders */
    uint32_t sx_step = dw > 1 ? (uint32_t)((sw - 1) << 16) / (dw - 1) : 0;
    uint32_t sy_step = dh > 1 ? (uint32_t)((sh - 1) << 16) / (dh - 1) : 0;
    for (int oy = 0; oy < dh; oy++) {
        int py = dy + oy;
        if (py < 0 || py >= g_h) continue;
        uint32_t fy = (uint32_t)oy * sy_step;
        uint32_t* drow = g_back + py * g_w;
        uint32_t fx = 0;
        for (int ox = 0; ox < dw; ox++, fx += sx_step) {
            int px = dx + ox;
            if (px < 0 || px >= g_w || clipped_out(px, py)) continue;
            uint32_t p = bilinear(src, sw, sh, fx, fy);
            uint8_t pa = (p >> 24) & 0xFF;
            if (pa == 0) continue;
            drow[px] = (pa == 255) ? (p | 0xFF000000u) : fb_blend_pixel(drow[px], p);
        }
    }
    mark(dx, dy, dw, dh);
}

void fb_draw_hline(int x, int y, int w, uint32_t argb) {
    fb_fill_rect(x, y, w, 1, argb);
}
void fb_draw_vline(int x, int y, int h, uint32_t argb) {
    fb_fill_rect(x, y, 1, h, argb);
}

/* ─── Gradients ──────────────────────────────────────────────────────── */
void fb_fill_grad_v(int x, int y, int w, int h, uint32_t top, uint32_t bot) {
    if (!g_ready || h <= 0) return;
    int r1=(top>>16)&0xFF, g1=(top>>8)&0xFF, b1=top&0xFF;
    int r2=(bot>>16)&0xFF, g2=(bot>>8)&0xFF, b2=bot&0xFF;
    int hm = h > 1 ? h-1 : 1;
    for (int dy = 0; dy < h; dy++) {
        int py = y + dy; if (py < 0 || py >= g_h) continue;
        uint8_t r = (uint8_t)(r1 + (r2-r1)*dy/hm);
        uint8_t g = (uint8_t)(g1 + (g2-g1)*dy/hm);
        uint8_t b = (uint8_t)(b1 + (b2-b1)*dy/hm);
        uint32_t c = 0xFF000000u | ((uint32_t)r<<16) | ((uint32_t)g<<8) | b;
        int x1 = x<0?0:x, x2 = x+w; if (x2>g_w) x2=g_w;
        int y1c = py, y2c = py + 1;
        clip_span(&x1, &y1c, &x2, &y2c);
        if (y1c >= y2c) continue;
        uint32_t* row = g_back + py * g_w;
        for (int px = x1; px < x2; px++) row[px] = c;
    }
    mark(x, y, w, h);
}

void fb_fill_grad_h(int x, int y, int w, int h, uint32_t left, uint32_t right) {
    if (!g_ready || w <= 0) return;
    int r1=(left>>16)&0xFF, g1=(left>>8)&0xFF, b1=left&0xFF;
    int r2=(right>>16)&0xFF, g2=(right>>8)&0xFF, b2=right&0xFF;
    int wm = w > 1 ? w-1 : 1;
    for (int dx = 0; dx < w; dx++) {
        int px = x + dx; if (px < 0 || px >= g_w) continue;
        uint8_t r = (uint8_t)(r1 + (r2-r1)*dx/wm);
        uint8_t g = (uint8_t)(g1 + (g2-g1)*dx/wm);
        uint8_t b = (uint8_t)(b1 + (b2-b1)*dx/wm);
        uint32_t c = 0xFF000000u | ((uint32_t)r<<16) | ((uint32_t)g<<8) | b;
        int y1 = y<0?0:y, y2 = y+h; if (y2>g_h) y2=g_h;
        int x1c = px, x2c = px + 1;
        clip_span(&x1c, &y1, &x2c, &y2);
        if (x1c >= x2c) continue;
        for (int py = y1; py < y2; py++) g_back[py * g_w + px] = c;
    }
    mark(x, y, w, h);
}

/* ─── Anti-aliased shapes ────────────────────────────────────────────── */

/* Coverage (0..256) of the pixel whose centre is d8 (8.8 px) from the arc
 * centre, for a disc of radius r px: full inside, 1px AA ramp at the rim. */
static inline int arc_coverage(uint32_t d8, int r) {
    int edge = r * 256 + 128;
    int cov = edge - (int)d8;
    if (cov < 0) cov = 0;
    if (cov > 256) cov = 256;
    return cov;
}

/* Distance (8.8) from pixel (px,py) centre to point (cx,cy) in px units */
static inline uint32_t pixel_dist8(int px, int py, int cx, int cy) {
    int dx = cx * 256 - (px * 256 + 128);
    int dy = cy * 256 - (py * 256 + 128);
    return isqrt32((uint32_t)(dx * dx) + (uint32_t)(dy * dy));
}

static inline void blend_cov(int x, int y, uint32_t argb, uint32_t a, int cov) {
    if (cov <= 0) return;
    uint32_t sa = (a * (uint32_t)cov) >> 8;
    if (sa == 0) return;
    bp_blend(x, y, (sa << 24) | (argb & 0x00FFFFFF));
}

void fb_fill_rounded_rect(int x, int y, int w, int h, int r, uint32_t argb) {
    if (!g_ready || w <= 0 || h <= 0) return;
    uint32_t a = (argb >> 24) ? (argb >> 24) : 255;
    uint32_t fill = (a << 24) | (argb & 0x00FFFFFF);
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r <= 0) {
        if (a == 255) fb_fill_rect(x, y, w, h, fill);
        else fb_fill_rect_blend(x, y, w, h, fill);
        return;
    }

    /* Straight spans */
    if (a == 255) {
        fb_fill_rect(x + r, y, w - 2*r, h, fill);
        fb_fill_rect(x, y + r, r, h - 2*r, fill);
        fb_fill_rect(x + w - r, y + r, r, h - 2*r, fill);
    } else {
        fb_fill_rect_blend(x + r, y, w - 2*r, h, fill);
        fb_fill_rect_blend(x, y + r, r, h - 2*r, fill);
        fb_fill_rect_blend(x + w - r, y + r, r, h - 2*r, fill);
    }

    /* AA corners: arc centres sit r px inside each corner */
    int cxs[2] = { x + r, x + w - r };
    int cys[2] = { y + r, y + h - r };
    for (int cy = 0; cy < 2; cy++) {
        for (int cx = 0; cx < 2; cx++) {
            int bx = cx ? x + w - r : x;     /* corner box origin */
            int by = cy ? y + h - r : y;
            for (int py = by; py < by + r; py++) {
                for (int px = bx; px < bx + r; px++) {
                    uint32_t d8 = pixel_dist8(px, py, cxs[cx], cys[cy]);
                    int cov = arc_coverage(d8, r);
                    if (cov >= 256 && a == 255) bp(px, py, fill);
                    else blend_cov(px, py, argb, a, cov);
                }
            }
        }
    }
    mark(x, y, w, h);
}

void fb_stroke_rounded_rect(int x, int y, int w, int h, int r, uint32_t argb) {
    if (!g_ready || w <= 1 || h <= 1) return;
    uint32_t a = (argb >> 24) ? (argb >> 24) : 255;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r < 0) r = 0;

    /* Straight 1px edges between the corner arcs */
    uint32_t c = (a << 24) | (argb & 0x00FFFFFF);
    fb_fill_rect_blend(x + r, y, w - 2*r, 1, c);
    fb_fill_rect_blend(x + r, y + h - 1, w - 2*r, 1, c);
    fb_fill_rect_blend(x, y + r, 1, h - 2*r, c);
    fb_fill_rect_blend(x + w - 1, y + r, 1, h - 2*r, c);
    if (r <= 0) { mark(x, y, w, h); return; }

    /* AA ring segments at the corners: coverage peaks on the stroke path
     * (radius r - 0.5 from the arc centre) and falls off over 1px */
    int ring8 = r * 256 - 128;
    int cxs[2] = { x + r, x + w - r };
    int cys[2] = { y + r, y + h - r };
    for (int cy = 0; cy < 2; cy++) {
        for (int cx = 0; cx < 2; cx++) {
            int bx = cx ? x + w - r : x;
            int by = cy ? y + h - r : y;
            for (int py = by; py < by + r; py++) {
                for (int px = bx; px < bx + r; px++) {
                    int d8 = (int)pixel_dist8(px, py, cxs[cx], cys[cy]);
                    int dev = d8 - ring8; if (dev < 0) dev = -dev;
                    int cov = 256 - dev;
                    blend_cov(px, py, argb, a, cov);
                }
            }
        }
    }
    mark(x, y, w, h);
}

void fb_fill_circle(int cx, int cy, int r, uint32_t argb) {
    if (!g_ready || r <= 0) return;
    uint32_t a = (argb >> 24) ? (argb >> 24) : 255;
    uint32_t fill = (a << 24) | (argb & 0x00FFFFFF);
    for (int py = cy - r; py <= cy + r; py++) {
        for (int px = cx - r; px <= cx + r; px++) {
            uint32_t d8 = pixel_dist8(px, py, cx, cy);
            int cov = arc_coverage(d8, r);
            if (cov >= 256 && a == 255) bp(px, py, fill);
            else blend_cov(px, py, argb, a, cov);
        }
    }
    mark(cx - r, cy - r, 2*r + 1, 2*r + 1);
}

/* Set every pixel of the target to an exact value, alpha included
 * (window surfaces start transparent) */
void fb_clear(uint32_t argb) {
    if (!g_ready) return;
    int x1 = 0, y1 = 0, x2 = g_w, y2 = g_h;
    clip_span(&x1, &y1, &x2, &y2);
    for (int y = y1; y < y2; y++) {
        uint32_t* row = g_back + (size_t)y * g_w;
        for (int x = x1; x < x2; x++) row[x] = argb;
    }
    mark(x1, y1, x2 - x1, y2 - y1);
}

/* Anti-aliased line of the given thickness with round ends: every pixel
 * in reach gets coverage from its distance to the segment. Coordinates
 * are worked in 1/8 px so every product fits in 32 bits (no libgcc). */
void fb_draw_line(int x0, int y0, int x1, int y1, int thickness, uint32_t argb) {
    if (!g_ready) return;
    if (thickness < 1) thickness = 1;
    if (thickness > 64) thickness = 64;
    uint32_t a = (argb >> 24) ? (argb >> 24) : 255;
    int half = thickness * 4;                    /* half width, 1/8 px  */
    int pad = thickness / 2 + 2;
    int minx = (x0 < x1 ? x0 : x1) - pad, maxx = (x0 > x1 ? x0 : x1) + pad;
    int miny = (y0 < y1 ? y0 : y1) - pad, maxy = (y0 > y1 ? y0 : y1) + pad;
    int ax = x0 * 8 + 4, ay = y0 * 8 + 4;
    int dx = (x1 - x0) * 8, dy = (y1 - y0) * 8;
    int len2 = dx * dx + dy * dy;
    int len2s = len2 >> 8;                        /* for t in 0..256     */
    for (int py = miny; py <= maxy; py++) {
        if (py < 0 || py >= g_h) continue;
        for (int px = minx; px <= maxx; px++) {
            if (px < 0 || px >= g_w) continue;
            int qx = px * 8 + 4 - ax, qy = py * 8 + 4 - ay;
            int dot = qx * dx + qy * dy;
            int ex, ey;
            if (len2 == 0 || dot <= 0) { ex = qx; ey = qy; }
            else if (dot >= len2) { ex = qx - dx; ey = qy - dy; }
            else {
                int t = len2s ? dot / len2s : 0;  /* 0..256 */
                if (t > 256) t = 256;
                ex = qx - (dx * t >> 8);
                ey = qy - (dy * t >> 8);
            }
            int d = (int)isqrt32((uint32_t)(ex * ex + ey * ey));   /* 1/8 px */
            int cov = (half + 4 - d) * 32;        /* to 0..256 scale     */
            if (cov <= 0) continue;
            if (cov > 256) cov = 256;
            blend_cov(px, py, argb, a, cov);
        }
    }
    mark(minx, miny, maxx - minx + 1, maxy - miny + 1);
}

void fb_shadow_rounded_rect(int x, int y, int w, int h, int r,
                            int blur, uint32_t argb) {
    if (!g_ready || w <= 0 || h <= 0 || blur <= 0) return;
    uint32_t base_a = (argb >> 24) & 0xFF;
    if (base_a == 0) return;
    uint32_t rgb = argb & 0x00FFFFFF;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;

    int x0 = x - blur, y0 = y - blur;
    int x1 = x + w + blur, y1 = y + h + blur;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > g_w) x1 = g_w;
    if (y1 > g_h) y1 = g_h;
    clip_span(&x0, &y0, &x1, &y1);

    /* Inner edges of the rounded-rect "core" the distance is measured to */
    int ix0 = (x + r) * 256, ix1 = (x + w - r) * 256;
    int iy0 = (y + r) * 256, iy1 = (y + h - r) * 256;
    int r8 = r * 256, b8 = blur * 256;

    for (int py = y0; py < y1; py++) {
        int pcy = py * 256 + 128;
        int qy = (pcy < iy0) ? iy0 - pcy : (pcy > iy1) ? pcy - iy1 : 0;
        for (int px = x0; px < x1; px++) {
            int pcx = px * 256 + 128;
            int qx = (pcx < ix0) ? ix0 - pcx : (pcx > ix1) ? pcx - ix1 : 0;

            int d8;
            if (qx == 0)      d8 = qy - r8;
            else if (qy == 0) d8 = qx - r8;
            else              d8 = (int)isqrt32((uint32_t)(qx >> 4) * (qx >> 4)
                                              + (uint32_t)(qy >> 4) * (qy >> 4)) * 16 - r8;
            if (d8 <= 0 || d8 >= b8) continue;     /* under the rect / out of range */

            /* Quadratic falloff approximates a gaussian penumbra */
            uint32_t t = 256 - (uint32_t)d8 * 256 / (uint32_t)b8;   /* 0..256 */
            uint32_t fall = (t * t) >> 8;
            uint32_t sa = (base_a * fall) >> 8;
            if (sa) bp_blend(px, py, (sa << 24) | rgb);
        }
    }
    mark(x - blur, y - blur, w + 2*blur, h + 2*blur);
}

/* ─── System text engine (Inter, JetBrains Mono, Noto Sans Bengali) ───── */
static const ifont_face_t* font_face(int font) {
    if (font < 0 || font >= IFONT_COUNT) font = IFONT_BODY;
    return &g_ifonts[font];
}

/* ── Unicode text: Latin (Inter / JetBrains Mono) and Bengali (Noto Sans Bengali)
 *
 * Text is UTF-8. Bengali is shaped from tables baked at build time (see
 * tools/generate_bengali_font.py): the longest prepared sequence wins, a
 * pre-base vowel sign that follows a conjunct is moved in front of it, and
 * marks are zero-width glyphs that sit on what came before. */

#define TEXT_MAX_CODEPOINTS 512

static int is_bengali(uint32_t cp) {
    return (cp >= 0x0980 && cp <= 0x09FF) || cp == 0x0964 || cp == 0x0965;
}

static int is_prebase_sign(uint32_t cp) {
    return cp == 0x09BF || cp == 0x09C7 || cp == 0x09C8;
}

/* Decode UTF-8; malformed bytes become '?' */
static int utf8_decode(const char* s, uint32_t* out, int max) {
    const unsigned char* p = (const unsigned char*)s;
    int n = 0;
    while (*p && n < max) {
        uint32_t c = *p;
        int extra = 0;
        if (c < 0x80)              { p++; }
        else if ((c & 0xE0) == 0xC0) { c &= 0x1F; extra = 1; p++; }
        else if ((c & 0xF0) == 0xE0) { c &= 0x0F; extra = 2; p++; }
        else if ((c & 0xF8) == 0xF0) { c &= 0x07; extra = 3; p++; }
        else                       { c = '?'; p++; }
        for (int k = 0; k < extra; k++) {
            if ((*p & 0xC0) != 0x80) { c = '?'; break; }
            c = (c << 6) | (*p & 0x3F);
            p++;
        }
        out[n++] = c;
    }
    return n;
}

/* Bengali face used with each RITOS_FONT_* id (see
 * tools/generate_bengali_font.py for the list of Bengali faces) */
static const uint8_t g_bengali_for_font[IFONT_COUNT] = {
    0,  /* small     */
    1,  /* body      */
    2,  /* body bold */
    3,  /* title     */
    4,  /* h2        */
    4,  /* h1        */
    1,  /* mono      */
    5,  /* subtitle  */
    4,  /* display   */
    6,  /* caption   */
};

static const bfont_face_t* bengali_face(int font) {
    if (font < 0 || font >= IFONT_COUNT) font = IFONT_BODY;
    int b = g_bengali_for_font[font];
    if (b >= BFONT_FACE_COUNT) b = BFONT_FACE_COUNT - 1;
    return &g_bfonts[b];
}

/* Longest prepared sequence at cps[0..n) */
static const bfont_entry_t* bengali_match(const bfont_face_t* f, const uint32_t* cps, int n) {
    int lo = 0, hi = f->count;
    while (lo < hi) {                       /* first entry with cp[0] >= cps[0] */
        int mid = (lo + hi) / 2;
        if (f->entries[mid].cp[0] < cps[0]) lo = mid + 1; else hi = mid;
    }
    for (int i = lo; i < f->count && f->entries[i].cp[0] == cps[0]; i++) {
        const bfont_entry_t* e = &f->entries[i];
        if (e->len > n) continue;
        int k = 1;
        while (k < e->len && e->cp[k] == cps[k]) k++;
        if (k == e->len) return e;
    }
    return 0;
}

static const bfont_entry_t* bengali_single(const bfont_face_t* f, uint32_t cp) {
    return bengali_match(f, &cp, 1);
}

typedef struct {
    int draw;
    uint32_t argb, alpha;
    int min_x, max_x, max_y;
} text_pen_t;

static void blit_coverage(const uint8_t* cov, int gx, int gy, int w, int h,
                          uint32_t rgb, uint32_t a) {
    for (int ry = 0; ry < h; ry++) {
        int py = gy + ry;
        if (py < 0 || py >= g_h) { cov += w; continue; }
        uint32_t* row = g_back + py * g_w;
        for (int rx = 0; rx < w; rx++) {
            uint8_t cv = cov[rx];
            if (!cv) continue;
            int px = gx + rx;
            if (px < 0 || px >= g_w || clipped_out(px, py)) continue;
            uint32_t sa = ((uint32_t)cv * a) / 255;
            if (sa >= 255) row[px] = 0xFF000000u | rgb;
            else if (sa)   row[px] = fb_blend_pixel(row[px], (sa << 24) | rgb);
        }
        cov += w;
    }
}

static int put_bengali(const bfont_face_t* f, const bfont_entry_t* e, int pen, int top,
                       text_pen_t* t) {
    if (t->draw && e->w && e->h)
        blit_coverage(f->bitmap + e->off, pen + e->bx, top + e->by, e->w, e->h,
                      t->argb & 0x00FFFFFF, t->alpha);
    if (pen + e->bx < t->min_x) t->min_x = pen + e->bx;
    if (pen + e->bx + e->w > t->max_x) t->max_x = pen + e->bx + e->w;
    if (top + e->by + e->h > t->max_y) t->max_y = top + e->by + e->h;
    return e->adv;
}

/* Glyph slot of a code point: ASCII directly, the rest by search */
static int latin_index(uint32_t cp) {
    if (cp >= IFONT_FIRST && cp <= IFONT_LAST) return (int)(cp - IFONT_FIRST);
    int lo = 0, hi = IFONT_EXTRA_COUNT - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (g_ifont_extra[mid] == cp) return IFONT_LAST - IFONT_FIRST + 1 + mid;
        if (g_ifont_extra[mid] < cp) lo = mid + 1; else hi = mid - 1;
    }
    return '?' - IFONT_FIRST;
}

static int put_latin(const ifont_face_t* f, uint32_t cp, int pen, int top, text_pen_t* t) {
    const ifont_glyph_t* g = &f->glyphs[latin_index(cp)];
    if (t->draw && g->w && g->h)
        blit_coverage(f->bitmap + g->off, pen + g->bx, top + g->by, g->w, g->h,
                      t->argb & 0x00FFFFFF, t->alpha);
    if (pen + g->adv > t->max_x) t->max_x = pen + g->adv;
    if (top + f->line_h > t->max_y) t->max_y = top + f->line_h;
    return g->adv;
}

/* Lay out (and optionally draw) a string; returns the widest line */
static int text_layout(const char* s, int x, int y, int font, text_pen_t* t) {
    static uint32_t cps[TEXT_MAX_CODEPOINTS];
    const ifont_face_t* lf = font_face(font);
    const bfont_face_t* bf = bengali_face(font);
    int n = utf8_decode(s, cps, TEXT_MAX_CODEPOINTS);
    int pen = x, top = y, widest = 0;
    t->min_x = t->max_x = x;
    t->max_y = y;

    for (int i = 0; i < n; ) {
        uint32_t cp = cps[i];
        if (cp == '\n') {
            if (pen - x > widest) widest = pen - x;
            pen = x; top += lf->line_h; i++;
            continue;
        }
        if (!is_bengali(cp)) {
            pen += put_latin(lf, cp, pen, top, t);
            i++;
            continue;
        }
        /* Bengali faces are smaller than the largest Latin ones: share
         * the baseline */
        int btop = top + (int)lf->ascent - (int)bf->ascent;
        const bfont_entry_t* e = bengali_match(bf, cps + i, n - i);
        if (!e) { pen += put_latin(lf, '?', pen, btop, t); i++; continue; }
        int used = e->len;
        uint32_t next = i + used < n ? cps[i + used] : 0;
        if (is_prebase_sign(next) || next == 0x09CB || next == 0x09CC) {
            /* Vowel sign written after a conjunct but shown before it;
             * the two-part signs U+09CB and U+09CC wrap around it (U+09C7 before,
             * U+09BE or U+09D7 after) */
            uint32_t pre = (next == 0x09CB || next == 0x09CC) ? 0x09C7 : next;
            const bfont_entry_t* pe = bengali_single(bf, pre);
            if (pe) pen += put_bengali(bf, pe, pen, btop, t);
            pen += put_bengali(bf, e, pen, btop, t);
            uint32_t post = next == 0x09CB ? 0x09BE : next == 0x09CC ? 0x09D7 : 0;
            if (post) {
                const bfont_entry_t* qe = bengali_single(bf, post);
                if (qe) pen += put_bengali(bf, qe, pen, btop, t);
            }
            used++;
        } else {
            pen += put_bengali(bf, e, pen, btop, t);
        }
        i += used;
    }
    if (pen - x > widest) widest = pen - x;
    return widest;
}

void fb_draw_text(const char* s, int x, int y, int font, uint32_t argb) {
    if (!g_ready || !s) return;
    text_pen_t t;
    t.draw  = 1;
    t.argb  = argb;
    t.alpha = (argb >> 24) ? (argb >> 24) : 255;
    text_layout(s, x, y, font, &t);
    mark(t.min_x - 2, y, t.max_x - t.min_x + 4, t.max_y - y + 4);
}

int fb_text_width(const char* s, int font) {
    if (!s) return 0;
    text_pen_t t;
    t.draw = 0;
    t.argb = 0; t.alpha = 0;
    return text_layout(s, 0, 0, font, &t);
}

int fb_font_height(int font) { return font_face(font)->line_h; }

/* ─── Legacy 8×16 bitmap text ────────────────────────────────────────── */
void fb_draw_char(char c, uint32_t fg, uint32_t bg, int x, int y, int transparent_bg) {
    if (!g_ready) return;
    uint32_t fgc = fg | 0xFF000000u;
    uint32_t bgc = bg | 0xFF000000u;
    const uint8_t* glyph = g_font_8x16[(unsigned char)c];
    for (int row = 0; row < 16; row++) {
        int py = y + row;
        if (py < 0 || py >= g_h) continue;
        uint8_t bits = glyph[row];
        for (int col = 0; col < 8; col++) {
            int px = x + col;
            if (px < 0 || px >= g_w) continue;
            if (bits & (0x80 >> col)) g_back[py * g_w + px] = fgc;
            else if (!transparent_bg) g_back[py * g_w + px] = bgc;
        }
    }
    mark(x, y, 8, 16);
}

void fb_draw_string(const char* s, uint32_t fg, uint32_t bg, int x, int y, int transparent_bg) {
    if (!g_ready || !s) return;
    int cx = x;
    while (*s) {
        if (*s == '\n') { y += 16; cx = x; s++; continue; }
        fb_draw_char(*s, fg, bg, cx, y, transparent_bg);
        cx += 8; s++;
    }
}

int fb_string_pixel_width(const char* s) {
    int n = 0;
    while (*s) { if (*s != '\n') n++; s++; }
    return n * 8;
}

void fb_draw_string_scaled(const char* s, uint32_t fg, int x, int y, int scale) {
    if (!g_ready || !s || scale < 1) return;
    uint32_t fgc = fg | 0xFF000000u;
    int cx = x;
    while (*s) {
        if (*s == '\n') { y += 16 * scale; cx = x; s++; continue; }
        const uint8_t* glyph = g_font_8x16[(unsigned char)*s];
        for (int row = 0; row < 16; row++) {
            uint8_t bits = glyph[row];
            if (!bits) continue;
            for (int col = 0; col < 8; col++) {
                if (!(bits & (0x80 >> col))) continue;
                fb_fill_rect(cx + col * scale, y + row * scale, scale, scale, fgc);
            }
        }
        cx += 8 * scale; s++;
    }
}

/* ─── Wallpaper ──────────────────────────────────────────────────────── */
/* Blobs emitted by tools/generate_wallpaper.py and linked into the kernel:
 * two little-endian uint32 (width, height) followed by w*h ARGB pixels.
 * width == 0 means no wallpaper was embedded. */
extern const uint32_t  g_wallpaper_count;
extern const uint32_t* const g_wallpaper_table[];

static uint32_t* g_wp_cache   = 0;   /* wallpaper pre-scaled to screen size */
static int       g_wp_cache_ok = 0;
static int       g_wp_selected = 0;

int fb_wallpaper_count(void) { return (int)g_wallpaper_count; }
int fb_wallpaper_selected(void) { return g_wp_selected; }

void fb_select_wallpaper(int index) {
    if (index < 0 || index >= (int)g_wallpaper_count) index = 0;
    if (index == g_wp_selected) return;
    g_wp_selected = index;
    g_wp_cache_ok = 0;                 /* rebuilt on the next draw */
}

/* Small preview of a wallpaper (for Settings): scaled into dst */
void fb_wallpaper_thumbnail(int index, uint32_t* dst, int w, int h) {
    if (index < 0 || index >= (int)g_wallpaper_count || w <= 0 || h <= 0) return;
    const uint32_t* blob = g_wallpaper_table[index];
    int ww = (int)blob[0], wh = (int)blob[1];
    if (ww <= 0 || wh <= 0) return;
    uint32_t sx = ((uint32_t)ww << 16) / (uint32_t)w;
    uint32_t sy = ((uint32_t)wh << 16) / (uint32_t)h;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            dst[y * w + x] = bilinear(blob + 2, ww, wh, (uint32_t)x * sx, (uint32_t)y * sy) | 0xFF000000u;
}

/* Small machines don't keep the screen-sized copy of the wallpaper: it is
 * scaled again whenever it is drawn (see fb_set_low_memory) */
static int g_wp_no_cache = 0;
void fb_set_low_memory(int low) { g_wp_no_cache = low; }
int  fb_low_memory(void) { return g_wp_no_cache; }

int fb_draw_wallpaper(void) {
    if (!g_ready || g_wallpaper_count == 0) return 0;
    const uint32_t* blob = g_wallpaper_table[g_wp_selected];
    int ww = (int)blob[0];
    int wh = (int)blob[1];
    if (ww <= 0 || wh <= 0) return 0;
    const uint32_t* src = blob + 2;

    /* The picture always has the size of the screen, whatever the target */
    int sw = g_target_active ? g_screen_w : g_w;
    int sh = g_target_active ? g_screen_h : g_h;

    /* Cover-fit: scale up so both axes are filled, crop the overflow,
     * keeping the crop centred. 16.16 fixed point, bilinear sampling.
     * All products stay below 2^31 (source/screen dims are a few
     * thousand), so plain 32-bit math avoids libgcc 64-bit division */
    uint32_t sx_step, sy_step;
    int crop_x = 0, crop_y = 0;
    if (ww * sh >= sw * wh) {
        /* source is wider: fit height, crop left/right */
        sy_step = ((uint32_t)wh << 16) / sh;
        sx_step = sy_step;
        crop_x = (ww - sw * wh / sh) / 2;
    } else {
        /* source is taller: fit width, crop top/bottom */
        sx_step = ((uint32_t)ww << 16) / sw;
        sy_step = sx_step;
        crop_y = (wh - sh * ww / sw) / 2;
    }

    int ox = g_target_active ? g_origin_x : 0;
    int oy = g_target_active ? g_origin_y : 0;

    if (g_wp_no_cache) {
        /* Scale straight into the target, only where the clip allows */
        int ty0 = 0, ty1 = g_h, tx0 = 0, tx1 = g_w;
        if (g_clip_on) {
            if (g_cy0 > ty0) ty0 = g_cy0;
            if (g_cy1 < ty1) ty1 = g_cy1;
            if (g_cx0 > tx0) tx0 = g_cx0;
            if (g_cx1 < tx1) tx1 = g_cx1;
        }
        for (int y = ty0; y < ty1; y++) {
            int sy = y + oy;
            if (sy < 0 || sy >= sh) continue;
            uint32_t fy = ((uint32_t)crop_y << 16) + (uint32_t)sy * sy_step;
            uint32_t* drow = g_back + (size_t)y * g_w;
            int x0 = tx0, x1 = tx1;
            if (x0 + ox < 0) x0 = -ox;
            if (x1 + ox > sw) x1 = sw - ox;
            uint32_t fx = ((uint32_t)crop_x << 16) + (uint32_t)(x0 + ox) * sx_step;
            for (int x = x0; x < x1; x++, fx += sx_step)
                drow[x] = bilinear(src, ww, wh, fx, fy) | 0xFF000000u;
        }
        mark(0, 0, g_w, g_h);
        return 1;
    }

    if (!g_wp_cache_ok) {
        if (!g_wp_cache) g_wp_cache = (uint32_t*)kmalloc((size_t)sw * sh * 4);
        if (!g_wp_cache) return 0;
        for (int y = 0; y < sh; y++) {
            uint32_t fy = ((uint32_t)crop_y << 16) + (uint32_t)y * sy_step;
            uint32_t* drow = g_wp_cache + (size_t)y * sw;
            uint32_t fx = (uint32_t)crop_x << 16;
            for (int x = 0; x < sw; x++, fx += sx_step) {
                drow[x] = bilinear(src, ww, wh, fx, fy) | 0xFF000000u;
            }
        }
        g_wp_cache_ok = 1;
    }

    /* Copy the part of the screen-sized picture this target covers */
    for (int y = 0; y < g_h; y++) {
        int sy = y + oy;
        if (sy < 0 || sy >= sh) continue;
        int x0 = 0, x1 = g_w;
        if (x0 + ox < 0) x0 = -ox;
        if (x1 + ox > sw) x1 = sw - ox;
        if (x0 >= x1) continue;
        memcpy(g_back + (size_t)y * g_w + x0,
               g_wp_cache + (size_t)sy * sw + x0 + ox, (size_t)(x1 - x0) * 4);
    }
    mark(0, 0, g_w, g_h);
    return 1;
}

void fb_draw_char_grid(char c, uint8_t vga_fg, uint8_t vga_bg, int col, int row) {
    uint32_t fg = g_vga_palette[vga_fg & 0xF];
    uint32_t bg = g_vga_palette[vga_bg & 0xF];
    fb_draw_char(c, fg, bg, col * 8, row * 16, 0);
}

/* ─── Double-buffering ───────────────────────────────────────────────── */
void fb_clear_back(uint32_t argb) {
    if (!g_ready) return;
    uint32_t c = argb | 0xFF000000u;
    int n = g_w * g_h;
    for (int i = 0; i < n; i++) g_back[i] = c;
    mark(0, 0, g_w, g_h);
}

/* ─── Cursor overlay ─────────────────────────────────────────────────── */
#define CURSOR_MAX 32
static uint32_t g_cur_img[CURSOR_MAX * CURSOR_MAX];
static int g_cur_w = 0, g_cur_h = 0;        /* 0 = no cursor          */
static int g_cur_x = 0, g_cur_y = 0;        /* desired position       */
static int g_cur_drawn_x = -1, g_cur_drawn_y = -1;
static int g_cur_drawn = 0;                 /* stamped in VRAM now?   */
static fbrect_t g_page_cur[2];              /* cursor rect per page   */

void fb_set_cursor_image(const uint32_t* argb, int w, int h) {
    if (!argb || w <= 0 || h <= 0 || w > CURSOR_MAX || h > CURSOR_MAX) {
        g_cur_w = g_cur_h = 0;
        return;
    }
    for (int i = 0; i < w * h; i++) g_cur_img[i] = argb[i];
    g_cur_w = w; g_cur_h = h;
}

void fb_set_cursor_pos(int x, int y) {
    g_cur_x = x; g_cur_y = y;
}

static inline uint8_t* page_base(int page) {
    return (uint8_t*)g_fb + (uint32_t)page * (uint32_t)g_phys_h * g_pitch;
}

/* Scaled copy of a logical rectangle: each screen pixel samples the back
 * buffer bilinearly (exact pixel doubling at 200%) */
static void front_copy_scaled(int page, int x1, int y1, int x2, int y2) {
    int px0 = x1 * g_scale / 100 - 1, py0 = y1 * g_scale / 100 - 1;
    int px1 = (x2 * g_scale + 99) / 100 + 1, py1 = (y2 * g_scale + 99) / 100 + 1;
    if (px0 < 0) px0 = 0;
    if (py0 < 0) py0 = 0;
    if (px1 > g_phys_w) px1 = g_phys_w;
    if (py1 > g_phys_h) py1 = g_phys_h;
    uint8_t* base = page_base(page);
    uint32_t step = (100u << 16) / (uint32_t)g_scale;      /* logical px per screen px */
    for (int py = py0; py < py1; py++) {
        uint32_t* dst = (uint32_t*)(base + (uint32_t)py * g_pitch);
        int32_t fy = (int32_t)(py * step + step / 2) - 0x8000;
        if (fy < 0) fy = 0;
        int sy = fy >> 16, wy = (fy >> 8) & 0xFF;
        if (sy >= g_h - 1) { sy = g_h - 1; wy = 0; }
        const uint32_t* r0 = g_back + (size_t)sy * g_w;
        const uint32_t* r1 = wy ? r0 + g_w : r0;
        for (int px = px0; px < px1; px++) {
            int32_t fx = (int32_t)(px * step + step / 2) - 0x8000;
            if (fx < 0) fx = 0;
            int sx = fx >> 16, wx = (fx >> 8) & 0xFF;
            if (sx >= g_w - 1) { sx = g_w - 1; wx = 0; }
            if (g_scale == 200) { dst[px] = r0[sx]; continue; }
            uint32_t a = r0[sx], b = wx ? r0[sx + 1] : a;
            uint32_t c = r1[sx], d = wx ? r1[sx + 1] : c;
            uint32_t out = 0xFF000000u;
            for (int shift = 0; shift < 24; shift += 8) {
                uint32_t ca = (a >> shift) & 0xFF, cb = (b >> shift) & 0xFF;
                uint32_t cc = (c >> shift) & 0xFF, cd = (d >> shift) & 0xFF;
                uint32_t top = ca * (256 - wx) + cb * wx;
                uint32_t bot = cc * (256 - wx) + cd * wx;
                out |= ((top * (256 - wy) + bot * wy) >> 16) << shift;
            }
            dst[px] = out;
        }
    }
}

/* Copy a back-buffer rectangle to the given VRAM page (clipped) */
static void front_copy(int page, int x, int y, int w, int h) {
    int x1 = x < 0 ? 0 : x;
    int y1 = y < 0 ? 0 : y;
    int x2 = x + w; if (x2 > g_w) x2 = g_w;
    int y2 = y + h; if (y2 > g_h) y2 = g_h;
    if (x1 >= x2 || y1 >= y2) return;
    if (g_scale != 100) { front_copy_scaled(page, x1, y1, x2, y2); return; }
    size_t bytes = (size_t)(x2 - x1) * 4;
    uint8_t* base = page_base(page);
    for (int py = y1; py < y2; py++) {
        uint32_t* src = g_back + (size_t)py * g_w + x1;
        uint32_t* dst = (uint32_t*)(base + (uint32_t)py * g_pitch) + x1;
        memcpy(dst, src, bytes);
    }
}

static void front_copy_rect(int page, const fbrect_t* r) {
    if (r->valid) front_copy(page, r->x0, r->y0, r->x1 - r->x0, r->y1 - r->y0);
}

/* Alpha-stamp the cursor into the given VRAM page over the scene */
/* The cursor keeps its size on a scaled screen: in logical pixels it
 * covers this much */
static int cursor_logical(int n) { return g_scale == 100 ? n : n * 100 / g_scale + 2; }

static void cursor_stamp_scaled(int page) {
    uint8_t* base = page_base(page);
    int cx = g_cur_x * g_scale / 100, cy = g_cur_y * g_scale / 100;
    for (int sy = 0; sy < g_cur_h; sy++) {
        int py = cy + sy;
        if (py < 0 || py >= g_phys_h) continue;
        uint32_t* frow = (uint32_t*)(base + (uint32_t)py * g_pitch);
        for (int sx = 0; sx < g_cur_w; sx++) {
            int px = cx + sx;
            if (px < 0 || px >= g_phys_w) continue;
            uint32_t p = g_cur_img[sy * g_cur_w + sx];
            uint8_t pa = (p >> 24) & 0xFF;
            if (pa == 0) continue;
            frow[px] = (pa == 255) ? p : fb_blend_pixel(frow[px] | 0xFF000000u, p);
        }
    }
    g_cur_drawn_x = g_cur_x;
    g_cur_drawn_y = g_cur_y;
    g_cur_drawn = 1;
    g_page_cur[page] = (fbrect_t){ g_cur_x, g_cur_y, g_cur_x + cursor_logical(g_cur_w),
                                   g_cur_y + cursor_logical(g_cur_h), 1 };
}

static void cursor_stamp(int page) {
    if (g_cur_w <= 0) { g_cur_drawn = 0; g_page_cur[page].valid = 0; return; }
    if (g_scale != 100) { cursor_stamp_scaled(page); return; }
    uint8_t* base = page_base(page);
    for (int sy = 0; sy < g_cur_h; sy++) {
        int py = g_cur_y + sy;
        if (py < 0 || py >= g_h) continue;
        uint32_t* brow = g_back + (size_t)py * g_w;
        uint32_t* frow = (uint32_t*)(base + (uint32_t)py * g_pitch);
        for (int sx = 0; sx < g_cur_w; sx++) {
            int px = g_cur_x + sx;
            if (px < 0 || px >= g_w) continue;
            uint32_t p = g_cur_img[sy * g_cur_w + sx];
            uint8_t pa = (p >> 24) & 0xFF;
            if (pa == 0) continue;
            frow[px] = (pa == 255) ? p : fb_blend_pixel(brow[px], p);
        }
    }
    g_cur_drawn_x = g_cur_x;
    g_cur_drawn_y = g_cur_y;
    g_cur_drawn = 1;
    g_page_cur[page] = (fbrect_t){ g_cur_x, g_cur_y,
                                   g_cur_x + g_cur_w, g_cur_y + g_cur_h, 1 };
}

void fb_flush(void) {
    if (!g_ready || !g_back || !g_fb || g_target_active) return;

    int cursor_moved = g_cur_drawn &&
        (g_cur_drawn_x != g_cur_x || g_cur_drawn_y != g_cur_y);

    if (g_flip) {
        /* Tear-free path: bring the hidden page up to date with the back
         * buffer, stamp the cursor on it, then flip the scanout to it. */
        if (!g_dirty && !cursor_moved && g_cur_drawn) return;

        int t = g_page ^ 1;
        front_copy_rect(t, &g_stale[t]);      /* changes it missed       */
        front_copy_rect(t, &g_page_cur[t]);   /* erase its old cursor    */
        if (g_dirty)
            front_copy(t, g_dx0, g_dy0, g_dx1 - g_dx0, g_dy1 - g_dy0);
        cursor_stamp(t);

        g_stale[t].valid = 0;
        if (g_dirty)   /* the page we're leaving misses this frame */
            rect_union(&g_stale[g_page], g_dx0, g_dy0, g_dx1, g_dy1);
        g_dirty = 0;

        fb_hw_flip(t * g_phys_h);
        g_page = t;
        return;
    }

    /* Single-page path: erase the previously stamped cursor by re-copying
     * that rect from the (cursor-free) back buffer — unless the dirty
     * region is about to repaint it anyway. */
    if (g_cur_drawn && (cursor_moved || g_dirty))
        front_copy(0, g_cur_drawn_x, g_cur_drawn_y, cursor_logical(g_cur_w), cursor_logical(g_cur_h));

    if (g_dirty) {
        front_copy(0, g_dx0, g_dy0, g_dx1 - g_dx0, g_dy1 - g_dy0);
        g_dirty = 0;
    }

    cursor_stamp(0);
}

/* ─── Drawing targets ────────────────────────────────────────────────── */
void fb_target_set(uint32_t* pixels, int width, int height, int origin_x, int origin_y) {
    if (!g_ready || !pixels || width <= 0 || height <= 0) return;
    if (!g_target_active) {
        g_screen_back = g_back; g_screen_w = g_w; g_screen_h = g_h;
        g_saved_dirty = g_dirty;
        g_saved_dx0 = g_dx0; g_saved_dy0 = g_dy0;
        g_saved_dx1 = g_dx1; g_saved_dy1 = g_dy1;
        g_target_active = 1;
    }
    g_back = pixels; g_w = width; g_h = height;
    g_origin_x = origin_x; g_origin_y = origin_y;
    g_dirty = 0;
}

void fb_target_reset(void) {
    if (!g_target_active) return;
    g_back = g_screen_back; g_w = g_screen_w; g_h = g_screen_h;
    g_dirty = g_saved_dirty;
    g_dx0 = g_saved_dx0; g_dy0 = g_saved_dy0;
    g_dx1 = g_saved_dx1; g_dy1 = g_saved_dy1;
    g_target_active = 0;
}

int fb_screen_width(void)  { return g_target_active ? g_screen_w : g_w; }
int fb_screen_height(void) { return g_target_active ? g_screen_h : g_h; }

/* ─── Compositor helpers ─────────────────────────────────────────────── */
void fb_set_clip(int x0, int y0, int x1, int y1) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > g_w) x1 = g_w;
    if (y1 > g_h) y1 = g_h;
    g_cx0 = x0; g_cy0 = y0; g_cx1 = x1; g_cy1 = y1;
    g_clip_on = 1;
}

void fb_clear_clip(void) { g_clip_on = 0; }

void fb_compose_surface(const uint32_t* src, int sw, int sh,
                        int x, int y, int opaque, int opacity) {
    if (!g_ready || !src || sw <= 0 || sh <= 0 || opacity <= 0) return;
    if (opacity > 255) opacity = 255;
    int x1 = x < 0 ? 0 : x, y1 = y < 0 ? 0 : y;
    int x2 = x + sw; if (x2 > g_w) x2 = g_w;
    int y2 = y + sh; if (y2 > g_h) y2 = g_h;
    clip_span(&x1, &y1, &x2, &y2);
    if (x1 >= x2 || y1 >= y2) return;
    for (int py = y1; py < y2; py++) {
        const uint32_t* srow = src + (size_t)(py - y) * sw + (x1 - x);
        uint32_t* drow = g_back + (size_t)py * g_w + x1;
        int n = x2 - x1;
        if (opacity == 255) {
            if (opaque) {
                memcpy(drow, srow, (size_t)n * 4);
                continue;
            }
            for (int i = 0; i < n; i++) {
                uint32_t p = srow[i];
                uint32_t a = p >> 24;
                if (a == 255)   drow[i] = p;
                else if (a)     drow[i] = fb_blend_pixel(drow[i], p);
            }
            continue;
        }
        /* Fading: scale every pixel's alpha */
        for (int i = 0; i < n; i++) {
            uint32_t p = srow[i];
            uint32_t a = opaque ? 255 : (p >> 24);
            a = a * (uint32_t)opacity / 255;
            if (a) drow[i] = fb_blend_pixel(drow[i], (a << 24) | (p & 0x00FFFFFFu));
        }
    }
    mark(x1, y1, x2 - x1, y2 - y1);
}

/* ─── Display mode ───────────────────────────────────────────────────── */

int __attribute__((weak)) fb_hw_list_modes(uint16_t (*out)[2], int max) {
    (void)out; (void)max;
    return 0;
}

uint32_t __attribute__((weak)) fb_hw_video_memory(void) { return 0; }

int fb_display_modes(int* widths, int* heights, int max) {
    uint16_t list[16][2];
    int n = fb_hw_list_modes(list, max < 16 ? max : 16);
    int have_current = 0;
    for (int i = 0; i < n; i++) {
        widths[i] = list[i][0];
        heights[i] = list[i][1];
        if (list[i][0] == g_phys_w && list[i][1] == g_phys_h) have_current = 1;
    }
    if (!have_current && n < max) { widths[n] = g_phys_w; heights[n] = g_phys_h; n++; }
    return n;
}

void fb_display_get(int* width, int* height, int* scale) {
    *width = g_phys_w; *height = g_phys_h; *scale = g_scale;
}

/* Switches the screen size and/or the interface scale. Everything on the
 * screen has to be drawn again afterwards. */
int fb_display_set(int width, int height, int scale) {
    if (!g_ready || g_target_active) return 0;
    if (scale != 100 && scale != 125 && scale != 150 && scale != 175 && scale != 200) return 0;
    if (width <= 0 || height <= 0) { width = g_phys_w; height = g_phys_h; }

    if (width != g_phys_w || height != g_phys_h) {
        uint32_t w = (uint32_t)g_phys_w, h = (uint32_t)g_phys_h, pitch = g_pitch;
        uint8_t bpp = 32;
        if (!fb_hw_set_mode((uint32_t)width, (uint32_t)height, &w, &h, &pitch, &bpp)) return 0;
        if ((int)w != width || (int)h != height) return 0;
        g_phys_w = (int)w; g_phys_h = (int)h; g_pitch = pitch;
        g_flip = fb_hw_flip_setup((uint64_t)(uint32_t)g_fb, g_phys_w, g_phys_h, 32, &g_pitch) >= 2;
        g_page = 0;
    }

    int lw = g_phys_w * 100 / scale, lh = g_phys_h * 100 / scale;
    if (lw != g_w || lh != g_h || !g_back) {
        kfree(g_back);
        g_back = (uint32_t*)kmalloc((size_t)lw * lh * 4);
        if (!g_back) {
            /* not enough memory for the new size: fall back to 100% */
            scale = 100; lw = g_phys_w; lh = g_phys_h;
            g_back = (uint32_t*)kmalloc((size_t)lw * lh * 4);
            if (!g_back) { g_ready = 0; return 0; }
        }
        for (size_t i = 0; i < (size_t)lw * lh; i++) g_back[i] = 0xFF000000u;
        g_w = lw; g_h = lh;
        /* the wallpaper is kept pre-scaled to the screen */
        kfree(g_wp_cache);
        g_wp_cache = 0;
        g_wp_cache_ok = 0;
    }
    g_scale = scale;
    g_stale[0] = (fbrect_t){0, 0, g_w, g_h, 1};
    g_stale[1] = (fbrect_t){0, 0, g_w, g_h, 1};
    g_page_cur[0].valid = g_page_cur[1].valid = 0;
    g_cur_drawn = 0;
    /* clear the whole screen once (also what lies outside a scaled image) */
    for (int page = 0; page < (g_flip ? 2 : 1); page++)
        for (int y = 0; y < g_phys_h; y++)
            memset(page_base(page) + (uint32_t)y * g_pitch, 0, (size_t)g_phys_w * 4);
    mark(0, 0, g_w, g_h);
    return 1;
}
