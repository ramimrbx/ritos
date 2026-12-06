/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef KERNEL_FB_H
#define KERNEL_FB_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Display-controller hook (port driver): switch the running mode to
 * want_w x want_h in 32-bit colour, or to the best size the controller and
 * its memory allow when want_w is 0 (also when the firmware's mode has
 * fewer colours). Updates w, h, pitch and bpp; 1 if the mode changed. */
int fb_hw_set_mode(uint32_t want_w, uint32_t want_h, uint32_t* w, uint32_t* h,
                   uint32_t* pitch, uint8_t* bpp);

/* Initialize framebuffer from multiboot info fields */
void fb_init(uint64_t phys_addr, uint32_t pitch, uint32_t width, uint32_t height, uint8_t bpp);

int  fb_is_available(void);
int  fb_get_width(void);
int  fb_get_height(void);

/* ─── Primitive drawing (pixel coordinates) ─────────────────────────── */
void fb_set_pixel(int x, int y, uint32_t argb);
void fb_fill_rect(int x, int y, int w, int h, uint32_t argb);
void fb_fill_rect_blend(int x, int y, int w, int h, uint32_t argb);
void fb_blit_argb(const uint32_t* src, int x, int y, int w, int h);
/* Bilinear scaled blit (alpha-blended), sw*sh source -> dw*dh dest */
void fb_blit_argb_scaled(const uint32_t* src, int sw, int sh,
                         int dx, int dy, int dw, int dh);
void fb_draw_hline(int x, int y, int w, uint32_t argb);
void fb_draw_vline(int x, int y, int h, uint32_t argb);

/* ─── Gradients ──────────────────────────────────────────────────────── */
void fb_fill_grad_v(int x, int y, int w, int h, uint32_t top, uint32_t bot);
void fb_fill_grad_h(int x, int y, int w, int h, uint32_t left, uint32_t right);

/* ─── Shapes (anti-aliased; colours may carry alpha) ─────────────────── */
void fb_fill_rounded_rect(int x, int y, int w, int h, int r, uint32_t argb);
void fb_stroke_rounded_rect(int x, int y, int w, int h, int r, uint32_t argb);
void fb_fill_circle(int cx, int cy, int r, uint32_t argb);
/* Soft analytic drop shadow around a rounded rect of the given geometry.
 * Only the area outside the rect is painted, so draw it before the rect. */
void fb_shadow_rounded_rect(int x, int y, int w, int h, int r,
                            int blur, uint32_t argb);

/* ─── System text engine (antialiased, proportional, UTF-8) ──────────── */
#define FB_FONT_SMALL      0   /* Regular 13px — captions, status     */
#define FB_FONT_BODY       1   /* Regular 15px — default UI text      */
#define FB_FONT_BODY_BOLD  2   /* SemiBold 15px — emphasis            */
#define FB_FONT_TITLE      3   /* Medium 14px — titlebars, buttons    */
#define FB_FONT_H2         4   /* SemiBold 21px — headings            */
#define FB_FONT_H1         5   /* SemiBold 38px — hero numbers        */
/* x,y is the top-left of the line box; '\n' starts a new line */
void fb_draw_text(const char* s, int x, int y, int font, uint32_t argb);
int  fb_text_width(const char* s, int font);
int  fb_font_height(int font);

/* ─── Legacy 8×16 bitmap text (terminal / monospace contexts) ────────── */
void fb_draw_char(char c, uint32_t fg, uint32_t bg, int x, int y, int transparent_bg);
void fb_draw_string(const char* s, uint32_t fg, uint32_t bg, int x, int y, int transparent_bg);
int  fb_string_pixel_width(const char* s);  /* Returns pixel width */
/* Integer-scaled text (always transparent background), for headings */
void fb_draw_string_scaled(const char* s, uint32_t fg, int x, int y, int scale);

/* ─── Wallpaper (embedded at build time, scaled to cover the screen) ─── */
/* Draws the wallpaper over the whole back buffer; 0 if none embedded */
int  fb_draw_wallpaper(void);

/* draw_char mapped to VGA char-grid coords (col*8, row*16) – compat shim */
void fb_draw_char_grid(char c, uint8_t vga_fg, uint8_t vga_bg, int col, int row);

/* ─── Double-buffering ───────────────────────────────────────────────── */
void fb_clear_back(uint32_t argb);
/* Presents the back buffer. With a flip-capable display controller the
 * frame is copied to the hidden VRAM page and flipped in atomically
 * (tear-free); otherwise only the dirty region is copied to the front. */
void fb_flush(void);

void fb_clear(uint32_t argb);
void fb_draw_line(int x0, int y0, int x1, int y1, int thickness, uint32_t argb);

/* Built-in wallpapers (tools/generate_wallpaper.py) */
int  fb_wallpaper_count(void);
int  fb_wallpaper_selected(void);
void fb_select_wallpaper(int index);
void fb_wallpaper_thumbnail(int index, uint32_t* dst, int width, int height);

/* ── Drawing targets ──────────────────────────────────────────────────
 * Primitives normally draw into the screen's back buffer. A window
 * surface can be made the target instead; origin is the screen point its
 * top-left corner stands for (used by the wallpaper). fb_flush does
 * nothing while a surface is the target. */
void fb_target_set(uint32_t* pixels, int width, int height, int origin_x, int origin_y);
void fb_target_reset(void);
int  fb_screen_width(void);
int  fb_screen_height(void);

/* ── Compositor helpers (screen target only) ────────────────────────── */
void fb_set_clip(int x0, int y0, int x1, int y1);   /* exclusive end */
void fb_clear_clip(void);
/* Put a window surface on screen at (x,y), honouring the clip; opaque
 * surfaces are copied row by row, others alpha-blended. opacity 0..255
 * fades the whole surface (animations). */
void fb_compose_surface(const uint32_t* pixels, int width, int height,
                        int x, int y, int opaque, int opacity);

/* ─── Hardware-style cursor overlay ──────────────────────────────────── */
/* The cursor is stamped straight into video memory at flush time, never
 * into the back buffer, so moving it does not require redrawing the
 * scene. Pass argb=0 to hide. */
void fb_set_cursor_image(const uint32_t* argb, int w, int h);
void fb_set_cursor_pos(int x, int y);

/* ─── Arch display-controller hooks (page flipping) ──────────────────── */
/* Provided by the port's display driver (weak no-op defaults in the
 * portable core). setup returns the number of full-screen pages the
 * controller exposes in VRAM (>=2 enables flipping) and may update the
 * pitch; flip moves the scanout origin to the given y offset in pixels. */
int  fb_hw_flip_setup(uint64_t phys_addr, int w, int h, int bpp, uint32_t* pitch_io);
/* Sizes the display controller can show, and its video memory (0 unknown) */
int      fb_hw_list_modes(uint16_t (*out)[2], int max);
uint32_t fb_hw_video_memory(void);

/* Display mode: physical size and interface scale in percent. Drawing
 * always uses the logical size (fb_get_width/height). */
int  fb_display_modes(int* widths, int* heights, int max);
void fb_display_get(int* width, int* height, int* scale);
int  fb_display_set(int width, int height, int scale);

/* On small machines (little RAM) the wallpaper is not kept pre-scaled */
void fb_set_low_memory(int low);
int  fb_low_memory(void);
void fb_hw_flip(int y_offset);

/* ─── Colour helpers ─────────────────────────────────────────────────── */
static inline uint32_t fb_rgb(uint8_t r, uint8_t g, uint8_t b) {
    return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}
static inline uint32_t fb_rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}
static inline uint32_t fb_blend_pixel(uint32_t dst, uint32_t src) {
    uint32_t sa = (src >> 24) & 0xFF;
    if (sa == 0)   return dst;
    if (sa == 255) return (src & 0x00FFFFFF) | 0xFF000000u;
    uint32_t dst_a = (dst >> 24) & 0xFF;
    if (dst_a == 255) {
        uint32_t da = 255 - sa;
        uint32_t r = ((src >> 16 & 0xFF) * sa + (dst >> 16 & 0xFF) * da) / 255;
        uint32_t g = ((src >>  8 & 0xFF) * sa + (dst >>  8 & 0xFF) * da) / 255;
        uint32_t b = ((src       & 0xFF) * sa + (dst       & 0xFF) * da) / 255;
        return 0xFF000000u | (r << 16) | (g << 8) | b;
    }
    /* Drawing onto a (partly) transparent window surface: proper "over"
     * so the compositor can blend the result onto what lies beneath. */
    if (dst_a == 0) return src;
    uint32_t keep = dst_a * (255 - sa) / 255;          /* dst weight */
    uint32_t out_a = sa + keep;
    uint32_t r = ((src >> 16 & 0xFF) * sa + (dst >> 16 & 0xFF) * keep) / out_a;
    uint32_t g = ((src >>  8 & 0xFF) * sa + (dst >>  8 & 0xFF) * keep) / out_a;
    uint32_t b = ((src       & 0xFF) * sa + (dst       & 0xFF) * keep) / out_a;
    return (out_a << 24) | (r << 16) | (g << 8) | b;
}

/* VGA 16-colour to 32-bit ARGB mapping */
extern const uint32_t g_vga_palette[16];

/* ─── Common colour constants ────────────────────────────────────────── */
#define FB_BLACK        0xFF000000u
#define FB_WHITE        0xFFFFFFFFu
/* Desktop gradient: deep indigo to midnight blue */
#define FB_DESKTOP_TOP  0xFF0E1628u
#define FB_DESKTOP_BOT  0xFF1A2240u
/* Bars */
#define FB_TASKBAR      0xF0111D36u
#define FB_TOPBAR       0xF00B1628u
/* Window decorations */
#define FB_WIN_TITLE1   0xFF1C2E54u
#define FB_WIN_TITLE2   0xFF14223Eu
#define FB_WIN_BODY     0xFFF4F6FFu
#define FB_WIN_BORDER   0xFF3A5A9Cu
/* Accent colours */
#define FB_ACCENT       0xFF5B8FFFu
#define FB_ACCENT2      0xFF3DCFC7u
/* Text */
#define FB_TEXT_LIGHT   0xFFECF0FFu
#define FB_TEXT_DIM     0xFF8BA4CCu
#define FB_TEXT_DARK    0xFF0D1628u
#define FB_TEXT_GREY    0xFF6E84A8u
/* Buttons */
#define FB_CLOSE_BTN    0xFFFF5F57u
#define FB_MIN_BTN      0xFFFEBC2Eu
#define FB_MAX_BTN      0xFF28C840u
/* Hover / selection */
#define FB_HOVER_BG     0xFF223460u
#define FB_SELECTED_BG  0xFF2A4280u
#define FB_SHADOW       0x80000000u

/* Layout constants */
#define FB_TASKBAR_H    48
#define FB_TITLEBAR_H   32
#define FB_ICON_SIZE    48

#ifdef __cplusplus
}
#endif

#endif /* KERNEL_FB_H */
