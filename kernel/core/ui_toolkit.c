// SPDX-License-Identifier: GPL-2.0-only
#include <kernel/ui_toolkit.h>
#include <kernel/debug_log.h>
#include <kernel/window_server.h>
#include <kernel/scheduler.h>
#include <kernel/interrupts.h>
#include <kernel/framebuffer.h>
#include <kernel/physical_memory.h>
#include <kernel/memory.h>
#include <kernel/string.h>
#include <rit/rbx_format.h>
#include <ui_icons.h>

/*
 * The UI toolkit (see ui_toolkit.h).
 *
 * Every toolkit window keeps a list of controls. The kernel paints the
 * whole window (title bar, background, controls) into the window's surface
 * whenever something changed, handles the pointer and the keyboard, and
 * tells the owning program only what matters to it: a button was clicked,
 * text changed, a list item was chosen.
 *
 * Like the window server, all of this runs in kernel code that is never
 * preempted, so no locking is needed.
 */

#define UI_MAX_WINDOWS   48
#define UI_MAX_CONTROLS  192
#define TITLE_H          40
#define CAPTION_W        46
#define RADIUS           8
#define ROW_H            36
#define MENU_ROW_H       32
#define MENU_SEP_H       9
#define SCROLLBAR_ZONE   12
#define TEXTBOX_MAX      1024
#define TEXTAREA_MAX     (512 * 1024)
#define CARET_BLINK_MS   530
#define DOUBLE_CLICK_MS  450
#define LINE_BUFFER      512
#define SETTLE_MS        24     /* a busy program's changes are drawn together */
#define SHOW_DEADLINE_MS 700    /* a new window appears by then at the latest */

/* ── Colours ──────────────────────────────────────────────────────────── *
 * Every colour the toolkit draws comes from the current theme, so light
 * and dark mode switch the whole interface at once. */

typedef struct {
	uint32_t window;
	uint32_t border;
	uint32_t text;
	uint32_t text2;
	uint32_t text3;
	uint32_t accent;
	uint32_t accent_hover;
	uint32_t accent_press;
	uint32_t accent_text;
	uint32_t on_accent;
	uint32_t on_accent_press;
	uint32_t control;
	uint32_t control_hover;
	uint32_t control_press;
	uint32_t control_alt;
	uint32_t stroke;
	uint32_t stroke_bottom;
	uint32_t subtle_hover;
	uint32_t subtle_press;
	uint32_t card;
	uint32_t card_stroke;
	uint32_t field;
	uint32_t field_rest;
	uint32_t field_hover;
	uint32_t field_line;
	uint32_t track;
	uint32_t danger;
	uint32_t danger_hover;
	uint32_t dark_bg;
	uint32_t dark_text;
	uint32_t menu;
	uint32_t menu_stroke;
	uint32_t line;
	uint32_t focus_outer;
	uint32_t focus_inner;
	uint32_t scroll_thumb;
	uint32_t row_selected;
	uint32_t nav_selected;
	uint32_t toggle_off;
	uint32_t toggle_off_hover;
	uint32_t toggle_stroke;
	uint32_t toggle_knob;
	uint32_t disabled_fill;
	uint32_t tile_hover;
	uint32_t selection;
	uint32_t close_press;
} theme_t;

static const theme_t g_light = {
	0xFFF3F3F3u,
	0x26000000u,
	0xE4000000u,
	0x9E000000u,
	0x5C000000u,
	0xFF0067C0u,
	0xFF1975C5u,
	0xFF3183CAu,
	0xFF005FB8u,
	0xFFFFFFFFu,
	0xC8FFFFFFu,
	0xFFFBFBFBu,
	0xFFF6F6F6u,
	0xFFF0F0F0u,
	0xFFF3F3F3u,
	0x14000000u,
	0x14000000u,
	0x0A000000u,
	0x06000000u,
	0xFFFBFBFBu,
	0x10000000u,
	0xFFFFFFFFu,
	0xFFFDFDFDu,
	0xFFF9F9F9u,
	0x72000000u,
	0x1F000000u,
	0xFFC42B1Cu,
	0xFFD13D2Fu,
	0xFF101114u,
	0xFFD4D7DDu,
	0xFFF9F9F9u,
	0x1F000000u,
	0x14000000u,
	0xE4000000u,
	0xB3FFFFFFu,
	0x72000000u,
	0x12000000u,
	0x0F000000u,
	0x06000000u,
	0x0F000000u,
	0x9E000000u,
	0xC8000000u,
	0xFFF5F5F5u,
	0x40000000u,
	0x660067C0u,
	0xFFC93A2Du
};

static const theme_t g_dark = {
	0xFF202020u,
	0x33FFFFFFu,
	0xFFFFFFFFu,
	0xC5FFFFFFu,
	0x5DFFFFFFu,
	0xFF4CC2FFu,
	0xFF48B1E8u,
	0xFF4296CCu,
	0xFF99EBFFu,
	0xFF000000u,
	0x80000000u,
	0xFF2D2D2Du,
	0xFF323232u,
	0xFF272727u,
	0xFF272727u,
	0x17FFFFFFu,
	0x0AFFFFFFu,
	0x0FFFFFFFu,
	0x0AFFFFFFu,
	0xFF2B2B2Bu,
	0x12FFFFFFu,
	0xFF1F1F1Fu,
	0xFF2D2D2Du,
	0xFF323232u,
	0x8AFFFFFFu,
	0x29FFFFFFu,
	0xFFC42B1Cu,
	0xFFD13D2Fu,
	0xFF0C0C0Cu,
	0xFFD4D7DDu,
	0xFF2C2C2Cu,
	0x33000000u,
	0x15FFFFFFu,
	0xFFFFFFFFu,
	0xB3000000u,
	0x8BFFFFFFu,
	0x0FFFFFFFu,
	0x0FFFFFFFu,
	0x00000000u,
	0x0FFFFFFFu,
	0xC5FFFFFFu,
	0xC5FFFFFFu,
	0xFF2A2A2Au,
	0x60FFFFFFu,
	0x8C2B6CB0u,
	0xFFC93A2Du
};

static const theme_t* g_theme = &g_light;

#define C_WINDOW         (g_theme->window)
#define C_BORDER         (g_theme->border)
#define C_TEXT           (g_theme->text)
#define C_TEXT2          (g_theme->text2)
#define C_TEXT3          (g_theme->text3)
#define C_ACCENT         (g_theme->accent)
#define C_ACCENT_HOVER   (g_theme->accent_hover)
#define C_ACCENT_PRESS   (g_theme->accent_press)
#define C_ACCENT_TEXT    (g_theme->accent_text)
#define C_ON_ACCENT      (g_theme->on_accent)
#define C_ON_ACCENT_PRESS (g_theme->on_accent_press)
#define C_CONTROL        (g_theme->control)
#define C_CONTROL_HOV    (g_theme->control_hover)
#define C_CONTROL_PRS    (g_theme->control_press)
#define C_CONTROL_ALT    (g_theme->control_alt)
#define C_STROKE         (g_theme->stroke)
#define C_STROKE_BOTTOM  (g_theme->stroke_bottom)
#define C_SUBTLE_HOV     (g_theme->subtle_hover)
#define C_SUBTLE_PRS     (g_theme->subtle_press)
#define C_CARD           (g_theme->card)
#define C_CARD_STROKE    (g_theme->card_stroke)
#define C_FIELD          (g_theme->field)
#define C_FIELD_REST     (g_theme->field_rest)
#define C_FIELD_HOVER    (g_theme->field_hover)
#define C_FIELD_LINE     (g_theme->field_line)
#define C_TRACK          (g_theme->track)
#define C_DANGER         (g_theme->danger)
#define C_DANGER_HOV     (g_theme->danger_hover)
#define C_DARK_BG        (g_theme->dark_bg)
#define C_DARK_TEXT      (g_theme->dark_text)
#define C_MENU           (g_theme->menu)
#define C_MENU_STROKE    (g_theme->menu_stroke)
#define C_LINE           (g_theme->line)
#define C_FOCUS_OUTER    (g_theme->focus_outer)
#define C_FOCUS_INNER    (g_theme->focus_inner)
#define C_SCROLL_THUMB   (g_theme->scroll_thumb)
#define C_ROW_SELECTED   (g_theme->row_selected)
#define C_NAV_SELECTED   (g_theme->nav_selected)
#define C_TOGGLE_OFF     (g_theme->toggle_off)
#define C_TOGGLE_OFF_HOVER (g_theme->toggle_off_hover)
#define C_TOGGLE_STROKE  (g_theme->toggle_stroke)
#define C_TOGGLE_KNOB    (g_theme->toggle_knob)
#define C_DISABLED_FILL  (g_theme->disabled_fill)
#define C_TILE_HOVER     (g_theme->tile_hover)
#define C_SELECTION      (g_theme->selection)
#define C_CLOSE_PRESS    (g_theme->close_press)

#define KIND_APP    1
#define KIND_MENU   2
#define KIND_DIALOG 3

typedef struct {
	char* text;
	char* detail;
	int   icon;
} list_item_t;

typedef struct {
	int       used;
	int       id;
	int       type;
	int       x, y, w, h;             /* client coordinates           */
	int       bx, by, bw, bh;         /* as placed by the program     */
	int       base_cw, base_ch;       /* client size at that time     */
	uint32_t  style;
	uint32_t  anchor;
	int       visible, enabled;
	int       value, max;
	uint32_t  color;
	char*     text;                   /* contents (text box: value)   */
	int       len, cap;
	char*     hint;                   /* text box placeholder         */
	int       caret;
	int       sel;                    /* selection: from sel to caret, -1 none */
	int       scroll;                 /* textbox: px; others: line/row */
	list_item_t* items;
	int       count, items_cap;
	int       hover_row;
	uint32_t* pixels;                 /* image or canvas              */
	int       pw, ph;
	uint32_t  frames;                 /* canvas: physical frames      */
} control_t;

typedef struct {
	int       used;
	int       window;                 /* window server id             */
	int       pid;
	int       kind;
	uint32_t  flags;                  /* UI_WINDOW_*                  */
	char      title[64];
	uint32_t  icon[16 * 16];
	int       has_icon;
	control_t* controls;
	int       next_control;
	int       focus, hover, pressed;  /* control ids                  */
	int       focus_visible;          /* keyboard focus ring          */
	int       caption_hover, caption_pressed;
	int       focused;                /* window has keyboard focus    */
	int       dirty;
	uint32_t  dirty_since;
	int       urgent;                 /* changed by input: draw at once */
	int       pending_show;           /* shown once the program is ready */
	uint32_t  show_deadline;
	uint32_t  last_title_click;
	uint32_t  close_requested;
	int       scroll_drag, scroll_grab;
	uint32_t  last_list_click;
	int       last_list_row;
	/* menus */
	ritos_menu_item* menu;
	int       menu_count;
	int       menu_hover;
	int       parent;                 /* window that gets the result  */
	int       system_target;          /* window menu: acts on this    */
	/* dialogs */
	int       dialog_buttons[4];
	int       dialog_button_count;
} uiwin_t;

static uiwin_t   g_ui[UI_MAX_WINDOWS];
static int       g_cascade = 0;
static int       g_caret_on = 1;
static uint32_t  g_caret_changed = 0;
static char      g_line[LINE_BUFFER];

extern const char* kernel_vfs_data(const char* path, int* length);

/* ── Helpers ──────────────────────────────────────────────────────────── */

static uiwin_t* find(int window) {
	if (window <= 0) return 0;
	for (int i = 0; i < UI_MAX_WINDOWS; i++)
		if (g_ui[i].used && g_ui[i].window == window) return &g_ui[i];
	return 0;
}

/* A toolkit window of the calling program */
static uiwin_t* mine(int window) {
	uiwin_t* u = find(window);
	return (u && u->pid == scheduler_current_pid()) ? u : 0;
}

static control_t* control(uiwin_t* u, int id) {
	if (!u || id <= 0) return 0;
	for (int i = 0; i < UI_MAX_CONTROLS; i++)
		if (u->controls[i].used && u->controls[i].id == id) return &u->controls[i];
	return 0;
}

/* Something changed. The window is drawn again once the program is
 * waiting for events (so a program building or updating its window is
 * drawn once, not once per call), or after SETTLE_MS at the latest. */
static void dirty(uiwin_t* u) {
	if (!u) return;
	if (!u->dirty) u->dirty_since = timer_milliseconds();
	u->dirty = 1;
	/* Changes made by the system itself (hover, typing, scrolling) show
	 * right away; the program's own changes wait until it is idle */
	if (!scheduler_current_pid()) u->urgent = 1;
	scheduler_notify_input();          /* wakes the compositor */
}

static int str_len(const char* s) {
	int n = 0;
	if (s) while (s[n]) n++;
	return n;
}

static char* str_dup(const char* s) {
	int n = str_len(s);
	char* d = (char*)kmalloc((size_t)n + 1);
	if (!d) return 0;
	if (n) memcpy(d, s, (size_t)n);
	d[n] = '\0';
	return d;
}

static void copy_text(char* dst, const char* src, int max) {
	int i = 0;
	if (src) while (src[i] && i < max - 1) { dst[i] = src[i]; i++; }
	dst[i] = '\0';
}

static int client_top(const uiwin_t* u) {
	return u->kind == KIND_MENU ? 0 : TITLE_H;
}

static void client_size(const uiwin_t* u, int* cw, int* ch) {
	int x, y, w, h;
	ws_window_rect(u->window, &x, &y, &w, &h);
	*cw = w;
	*ch = h - client_top(u);
}

static int font_for(uint32_t style) {
	switch (style & 0xF) {
	case UI_TEXT_CAPTION:  return RITOS_FONT_CAPTION;
	case UI_TEXT_STRONG:   return RITOS_FONT_BODY_BOLD;
	case UI_TEXT_SUBTITLE: return RITOS_FONT_SUBTITLE;
	case UI_TEXT_TITLE:    return RITOS_FONT_H2;
	case UI_TEXT_DISPLAY:  return RITOS_FONT_DISPLAY;
	case UI_TEXT_MONO:     return RITOS_FONT_MONO;
	case UI_TEXT_SMALL:    return RITOS_FONT_SMALL;
	default:               return RITOS_FONT_BODY;
	}
}

static int focusable(const control_t* c) {
	if (!c->visible || !c->enabled) return 0;
	switch (c->type) {
	case UI_BUTTON: case UI_TEXTBOX: case UI_TEXTAREA: case UI_LIST: case UI_TOGGLE:
		return 1;
	}
	return 0;
}

static int interactive(const control_t* c) {
	return focusable(c) || (c->visible && (c->type == UI_CANVAS || c->type == UI_IMAGE));
}

/* ── Text buffers ─────────────────────────────────────────────────────── */

static int text_reserve(control_t* c, int need) {
	if (need + 1 <= c->cap) return 1;
	int cap = c->cap ? c->cap : 64;
	while (cap < need + 1) cap *= 2;
	char* n = (char*)kmalloc((size_t)cap);
	if (!n) return 0;
	if (c->text && c->len) memcpy(n, c->text, (size_t)c->len);
	n[c->len] = '\0';
	if (c->text) kfree(c->text);
	c->text = n;
	c->cap = cap;
	return 1;
}

static int text_limit(const control_t* c) {
	return c->type == UI_TEXTAREA ? TEXTAREA_MAX : TEXTBOX_MAX;
}

static void text_set(control_t* c, const char* s) {
	int n = str_len(s);
	if (n > text_limit(c)) n = text_limit(c);
	c->len = 0;
	if (!text_reserve(c, n)) return;
	if (n) memcpy(c->text, s, (size_t)n);
	c->len = n;
	c->text[n] = '\0';
	if (c->caret > n) c->caret = n;
	c->sel = -1;
}

static void text_insert(control_t* c, const char* s, int n) {
	if (c->len + n > text_limit(c)) n = text_limit(c) - c->len;
	if (n <= 0 || !text_reserve(c, c->len + n)) return;
	for (int i = c->len; i >= c->caret; i--) c->text[i + n] = c->text[i];
	memcpy(c->text + c->caret, s, (size_t)n);
	c->len += n;
	c->caret += n;
}

/* UTF-8: step over whole characters */
static int prev_char(const control_t* c, int at) {
	if (at <= 0) return 0;
	at--;
	while (at > 0 && (c->text[at] & 0xC0) == 0x80) at--;
	return at;
}

static int next_char(const control_t* c, int at) {
	if (at >= c->len) return c->len;
	at++;
	while (at < c->len && (c->text[at] & 0xC0) == 0x80) at++;
	return at;
}

static void text_erase(control_t* c, int from, int to) {
	if (from < 0) from = 0;
	if (to > c->len) to = c->len;
	if (to <= from) return;
	for (int i = to; i <= c->len; i++) c->text[from + i - to] = c->text[i];
	c->len -= to - from;
	c->caret = from;
}

/* ── Selection and the clipboard ──────────────────────────────────────── */

#define CLIPBOARD_MAX (256 * 1024)
static char* g_clipboard = 0;
static int   g_clipboard_len = 0;

int ui_clipboard_set(const char* text, int length) {
	if (length < 0 || !text) length = 0;
	if (length > CLIPBOARD_MAX) length = CLIPBOARD_MAX;
	if (!g_clipboard) g_clipboard = (char*)kmalloc(CLIPBOARD_MAX + 1);
	if (!g_clipboard) return 0;
	if (length) memcpy(g_clipboard, text, (size_t)length);
	g_clipboard[length] = '\0';
	g_clipboard_len = length;
	return 1;
}

int ui_clipboard_get(char* out, int max) {
	if (out && max > 0) {
		int n = g_clipboard_len < max - 1 ? g_clipboard_len : max - 1;
		if (n > 0) memcpy(out, g_clipboard, (size_t)n);
		out[n < 0 ? 0 : n] = '\0';
	}
	return g_clipboard_len;
}

static int has_selection(const control_t* c) {
	return c->sel >= 0 && c->sel != c->caret;
}

static void selection(const control_t* c, int* from, int* to) {
	*from = c->sel < c->caret ? c->sel : c->caret;
	*to   = c->sel < c->caret ? c->caret : c->sel;
	if (*from < 0) *from = 0;
	if (*to > c->len) *to = c->len;
}

static int delete_selection(control_t* c) {
	if (!has_selection(c)) { c->sel = -1; return 0; }
	int a, b;
	selection(c, &a, &b);
	text_erase(c, a, b);
	c->sel = -1;
	return 1;
}

static void copy_selection(const control_t* c) {
	if (!has_selection(c)) return;
	int a, b;
	selection(c, &a, &b);
	ui_clipboard_set(c->text + a, b - a);
}

/* Copy [from, to) of a text into the shared line buffer */
static const char* slice(const char* s, int from, int to) {
	int n = to - from;
	if (n > LINE_BUFFER - 1) n = LINE_BUFFER - 1;
	if (n < 0) n = 0;
	if (n) memcpy(g_line, s + from, (size_t)n);
	g_line[n] = '\0';
	return g_line;
}

static int slice_width(const char* s, int from, int to, int font) {
	return fb_text_width(slice(s, from, to), font);
}

/* Lines of a text area: start offset of line n, or -1 */
static int line_start(const control_t* c, int n) {
	if (n == 0) return 0;
	int line = 0;
	for (int i = 0; i < c->len; i++)
		if (c->text[i] == '\n' && ++line == n) return i + 1;
	return -1;
}

static int line_end(const control_t* c, int start) {
	int i = start;
	while (i < c->len && c->text[i] != '\n') i++;
	return i;
}

static int line_count(const control_t* c) {
	int n = 1;
	for (int i = 0; i < c->len; i++) if (c->text[i] == '\n') n++;
	return n;
}

static int line_of(const control_t* c, int offset) {
	int n = 0;
	for (int i = 0; i < offset && i < c->len; i++) if (c->text[i] == '\n') n++;
	return n;
}

/* ── Pixel buffers (images, canvases) ─────────────────────────────────── */

static uint32_t* pixels_alloc(int w, int h, uint32_t* frames) {
	uint32_t bytes = (uint32_t)w * (uint32_t)h * 4u;
	uint32_t n = (bytes + PAGE_SIZE - 1) / PAGE_SIZE;
	uint32_t phys = pmm_alloc_contiguous(n);
	if (!phys) return 0;
	memset((void*)phys, 0, n * PAGE_SIZE);
	*frames = n;
	return (uint32_t*)phys;
}

static void pixels_free(control_t* c) {
	if (c->pixels && c->frames) pmm_free_contiguous((uint32_t)c->pixels, c->frames);
	c->pixels = 0; c->frames = 0; c->pw = c->ph = 0;
}

static void control_free(control_t* c) {
	if (c->text) kfree(c->text);
	if (c->hint) kfree(c->hint);
	for (int i = 0; i < c->count; i++) {
		if (c->items[i].text) kfree(c->items[i].text);
		if (c->items[i].detail) kfree(c->items[i].detail);
	}
	if (c->items) kfree(c->items);
	pixels_free(c);
	memset(c, 0, sizeof(*c));
}

/* Canvas buffers follow the control's size */
static void canvas_fit(control_t* c) {
	if (c->type != UI_CANVAS) return;
	int w = c->w > 0 ? c->w : 1, h = c->h > 0 ? c->h : 1;
	if (c->pixels && c->pw == w && c->ph == h) return;
	uint32_t frames;
	uint32_t* p = pixels_alloc(w, h, &frames);
	if (!p) return;
	if (c->pixels) {
		int cw = c->pw < w ? c->pw : w, chh = c->ph < h ? c->ph : h;
		for (int y = 0; y < chh; y++)
			memcpy(p + (size_t)y * w, c->pixels + (size_t)y * c->pw, (size_t)cw * 4);
		pixels_free(c);
	}
	c->pixels = p; c->frames = frames; c->pw = w; c->ph = h;
}

/* ── Layout ───────────────────────────────────────────────────────────── */

static void place(control_t* c, int cw, int ch) {
	int dx = cw - c->base_cw, dy = ch - c->base_ch;
	c->x = c->bx; c->w = c->bw;
	c->y = c->by; c->h = c->bh;
	if ((c->anchor & UI_ANCHOR_LEFT) && (c->anchor & UI_ANCHOR_RIGHT)) c->w = c->bw + dx;
	else if (c->anchor & UI_ANCHOR_RIGHT) c->x = c->bx + dx;
	if ((c->anchor & UI_ANCHOR_TOP) && (c->anchor & UI_ANCHOR_BOTTOM)) c->h = c->bh + dy;
	else if (c->anchor & UI_ANCHOR_BOTTOM) c->y = c->by + dy;
	if (c->w < 0) c->w = 0;
	if (c->h < 0) c->h = 0;
	canvas_fit(c);
}

static void layout(uiwin_t* u) {
	int cw, ch;
	client_size(u, &cw, &ch);
	for (int i = 0; i < UI_MAX_CONTROLS; i++)
		if (u->controls[i].used) place(&u->controls[i], cw, ch);
}

/* ── Painting ─────────────────────────────────────────────────────────── */

static int g_oy;     /* client top inside the surface while painting */

static void clip_to(int x, int y, int w, int h) {
	fb_set_clip(x, y + g_oy, x + w, y + g_oy + h);
}

static void text_at(const char* s, int x, int y, int font, uint32_t colour) {
	fb_draw_text(s, x, y + g_oy, font, colour);
}

static void rrect(int x, int y, int w, int h, int r, uint32_t c) {
	fb_fill_rounded_rect(x, y + g_oy, w, h, r, c);
}

static void rstroke(int x, int y, int w, int h, int r, uint32_t c) {
	fb_stroke_rounded_rect(x, y + g_oy, w, h, r, c);
}

static void icon_at(int icon, int x, int y) {
	if (icon < 1 || icon > UI_ICON_COUNT) return;
	fb_blit_argb(g_ui_icons[icon - 1], x, y + g_oy, UI_ICON_SIZE, UI_ICON_SIZE);
}

static void focus_ring(const uiwin_t* u, const control_t* c, int r) {
	if (u->focus != c->id || !u->focus_visible || !u->focused) return;
	rstroke(c->x - 3, c->y - 3, c->w + 6, c->h + 6, r + 3, C_FOCUS_OUTER);
	rstroke(c->x - 2, c->y - 2, c->w + 4, c->h + 4, r + 2, C_FOCUS_INNER);
}

static void scrollbar(int x, int y, int h, int first, int visible, int total, int dark) {
	if (total <= visible || h < 16) return;
	int thumb = h * visible / total;
	if (thumb < 24) thumb = 24;
	int range = total - visible;
	int pos = range ? (h - thumb) * first / range : 0;
	rrect(x, y + pos, 3, thumb, 1, dark ? 0x8CFFFFFFu : C_SCROLL_THUMB);
}

static void paint_label(const control_t* c) {
	int font = font_for(c->style);
	uint32_t colour = c->color ? c->color
	                : (c->style & UI_TEXT_ACCENT) ? C_ACCENT_TEXT
	                : (c->style & UI_TEXT_SECONDARY) ? C_TEXT2 : C_TEXT;
	if (!c->enabled) colour = C_TEXT3;
	if (!c->text) return;
	int lh = fb_font_height(font);
	clip_to(c->x, c->y, c->w, c->h);
	int y = c->y, i = 0;
	while (i <= c->len && y < c->y + c->h) {
		/* Next line: up to a newline, or (wrapping) up to the last space
		 * that still fits */
		int end = i;
		while (end < c->len && c->text[end] != '\n') end++;
		if ((c->style & UI_TEXT_WRAP) && slice_width(c->text, i, end, font) > c->w) {
			int fit = i, k = i;
			while (k < end) {
				int next = k;
				while (next < end && c->text[next] != ' ') next++;
				if (slice_width(c->text, i, next, font) > c->w && fit > i) break;
				fit = next;
				k = next + 1;
			}
			if (fit == i) fit = end;
			end = fit;
		}
		const char* s = slice(c->text, i, end);
		int w = fb_text_width(s, font);
		int x = c->x;
		if (c->style & UI_ALIGN_CENTER) x = c->x + (c->w - w) / 2;
		else if (c->style & UI_ALIGN_RIGHT) x = c->x + c->w - w;
		text_at(s, x, y, font, colour);
		y += lh;
		if (end >= c->len) break;
		i = end + 1;
	}
	fb_clear_clip();
}

static void paint_button(const uiwin_t* u, const control_t* c) {
	int hover = u->hover == c->id, press = u->pressed == c->id && hover;
	uint32_t fill, text = C_TEXT, stroke = C_STROKE;
	if (c->style & (UI_STYLE_ACCENT | UI_STYLE_DANGER)) {
		int danger = (c->style & UI_STYLE_DANGER) != 0;
		fill = press ? (danger ? C_DANGER : C_ACCENT_PRESS)
		     : hover ? (danger ? C_DANGER_HOV : C_ACCENT_HOVER)
		     : (danger ? C_DANGER : C_ACCENT);
		text = danger ? 0xFFFFFFFFu : press ? C_ON_ACCENT_PRESS : C_ON_ACCENT;
		stroke = 0x14FFFFFFu;
	} else if (c->style & UI_STYLE_SUBTLE) {
		fill = press ? C_SUBTLE_PRS : hover ? C_SUBTLE_HOV : 0;
		stroke = 0;
	} else {
		fill = press ? C_CONTROL_PRS : hover ? C_CONTROL_HOV
		     : (c->style & UI_STYLE_ALT) ? C_CONTROL_ALT : (c->color ? c->color : C_CONTROL);
		if (press) text = C_TEXT2;
	}
	if (!c->enabled) { fill = (c->style & UI_STYLE_SUBTLE) ? 0 : C_DISABLED_FILL; text = C_TEXT3; }
	if (fill) rrect(c->x, c->y, c->w, c->h, 4, fill);
	if (stroke) {
		rstroke(c->x, c->y, c->w, c->h, 4, stroke);
		if (!(c->style & (UI_STYLE_ACCENT | UI_STYLE_DANGER)) && !press)
			fb_fill_rect_blend(c->x + 4, c->y + c->h - 1 + g_oy, c->w - 8, 1, C_STROKE_BOTTOM);
	}
	if (c->text) {
		int font = (c->style & 0xF) ? font_for(c->style) : RITOS_FONT_BODY;
		int tw = fb_text_width(c->text, font);
		int th = fb_font_height(font);
		clip_to(c->x + 2, c->y, c->w - 4, c->h);
		text_at(c->text, c->x + (c->w - tw) / 2, c->y + (c->h - th) / 2, font, text);
		fb_clear_clip();
	}
	focus_ring(u, c, 4);
}

static void field_box(const uiwin_t* u, const control_t* c, int dark) {
	int focused = u->focus == c->id && u->focused;
	if (dark) {
		rrect(c->x, c->y, c->w, c->h, 6, c->color ? c->color : C_DARK_BG);
		return;
	}
	int hover = u->hover == c->id;
	rrect(c->x, c->y, c->w, c->h, 4, focused ? C_FIELD : hover ? C_FIELD_HOVER : C_FIELD_REST);
	rstroke(c->x, c->y, c->w, c->h, 4, C_STROKE);
	if (c->style & UI_STYLE_READ_ONLY) return;
	if (focused) fb_fill_rect(c->x + 1, c->y + c->h - 2 + g_oy, c->w - 2, 2, C_ACCENT);
	else fb_fill_rect_blend(c->x + 2, c->y + c->h - 1 + g_oy, c->w - 4, 1, C_FIELD_LINE);
}

static int caret_visible(const uiwin_t* u, const control_t* c) {
	return u->focus == c->id && u->focused && g_caret_on && !(c->style & UI_STYLE_READ_ONLY);
}

static void paint_textbox(uiwin_t* u, control_t* c) {
	int dark = (c->style & UI_STYLE_DARK) != 0;
	field_box(u, c, dark);
	int font = (c->style & 0xF) ? font_for(c->style) : RITOS_FONT_BODY;
	int th = fb_font_height(font);
	int tx = c->x + 11, ty = c->y + (c->h - th) / 2;
	int inner = c->w - 22;
	if (c->len == 0) {
		if (c->hint) {
			clip_to(tx, c->y, inner, c->h);
			text_at(c->hint, tx, ty, font, dark ? 0xFF7D838Cu : C_TEXT2);
			fb_clear_clip();
		}
	} else {
		/* keep the caret in view */
		int cx = slice_width(c->text, 0, c->caret, font);
		if (cx - c->scroll > inner) c->scroll = cx - inner;
		if (cx - c->scroll < 0) c->scroll = cx;
		clip_to(tx, c->y, inner, c->h);
		if (has_selection(c)) {
			int from, to;
			selection(c, &from, &to);
			int sx0 = slice_width(c->text, 0, from, font) - c->scroll;
			int sx1 = slice_width(c->text, 0, to, font) - c->scroll;
			rrect(tx + sx0, ty - 2, sx1 - sx0, th + 4, 2, C_SELECTION);
		}
		text_at(c->text, tx - c->scroll, ty, font, dark ? C_DARK_TEXT : c->enabled ? C_TEXT : C_TEXT3);
		fb_clear_clip();
	}
	if (caret_visible(u, c)) {
		int cx = c->len ? slice_width(c->text, 0, c->caret, font) - c->scroll : 0;
		fb_fill_rect(tx + cx, ty + 1 + g_oy, dark ? 2 : 1, th - 2, dark ? C_DARK_TEXT : C_TEXT);
	}
	if (!dark) focus_ring(u, c, 4);
}

static int textarea_line_h(const control_t* c) {
	return fb_font_height((c->style & 0xF) ? font_for(c->style) : RITOS_FONT_BODY) + 2;
}

static int textarea_rows(const control_t* c) {
	int r = (c->h - 16) / textarea_line_h(c);
	return r < 1 ? 1 : r;
}

static void textarea_follow_caret(control_t* c) {
	int line = line_of(c, c->caret), rows = textarea_rows(c);
	if (line < c->scroll) c->scroll = line;
	if (line >= c->scroll + rows) c->scroll = line - rows + 1;
	if (c->scroll < 0) c->scroll = 0;
}

static void paint_textarea(uiwin_t* u, control_t* c) {
	int dark = (c->style & UI_STYLE_DARK) != 0;
	field_box(u, c, dark);
	int font = (c->style & 0xF) ? font_for(c->style) : RITOS_FONT_BODY;
	int lh = textarea_line_h(c);
	int rows = textarea_rows(c);
	uint32_t colour = dark ? C_DARK_TEXT : C_TEXT;
	int tx = c->x + 12, ty = c->y + 8;
	int caret_line = line_of(c, c->caret);
	int total = line_count(c);
	clip_to(c->x + 4, c->y + 4, c->w - 8 - SCROLLBAR_ZONE / 2, c->h - 8);
	int start = c->len ? line_start(c, c->scroll) : 0;
	for (int r = 0; r < rows && start >= 0 && start <= c->len; r++) {
		int end = line_end(c, start);
		if (has_selection(c)) {
			int from, to;
			selection(c, &from, &to);
			int a = from > start ? from : start;
			int b = to < end ? to : end;
			if (a <= b && from <= end && to >= start) {
				int sx0 = slice_width(c->text, start, a, font);
				int sx1 = slice_width(c->text, start, b, font);
				if (to > end) sx1 += 6;                 /* the line break is selected */
				if (sx1 > sx0) rrect(tx + sx0, ty + r * lh, sx1 - sx0, lh, 2, C_SELECTION);
			}
		}
		if (end > start) text_at(slice(c->text, start, end), tx, ty + r * lh, font, colour);
		if (caret_visible(u, c) && caret_line == c->scroll + r) {
			int cx = slice_width(c->text, start, c->caret, font);
			fb_fill_rect(tx + cx, ty + r * lh + 1 + g_oy, 1, lh - 3, dark ? C_DARK_TEXT : C_TEXT);
		}
		if (end >= c->len) break;
		start = end + 1;
	}
	if (c->len == 0 && c->hint && !dark) text_at(c->hint, tx, ty, font, C_TEXT2);
	fb_clear_clip();
	scrollbar(c->x + c->w - 7, c->y + 6, c->h - 12, c->scroll, rows, total, dark);
	focus_ring(u, c, dark ? 6 : 4);
}

static int list_row_h(const control_t* c) {
	(void)c;
	return ROW_H;
}

static int list_rows(const control_t* c) {
	int r = (c->h - 8) / list_row_h(c);
	return r < 1 ? 1 : r;
}

static void list_follow(control_t* c) {
	int rows = list_rows(c);
	if (c->value < 0) return;
	if (c->value < c->scroll) c->scroll = c->value;
	if (c->value >= c->scroll + rows) c->scroll = c->value - rows + 1;
	if (c->scroll < 0) c->scroll = 0;
}

static void paint_list(uiwin_t* u, control_t* c) {
	int rh = list_row_h(c), rows = list_rows(c);
	int nav = (c->style & UI_STYLE_NAV) != 0;
	clip_to(c->x, c->y, c->w, c->h);
	for (int r = 0; r < rows; r++) {
		int i = c->scroll + r;
		if (i >= c->count) break;
		int ry = c->y + 4 + r * rh;
		int rx = c->x + 4, rw = c->w - 8 - (c->count > rows ? 6 : 0);
		const list_item_t* it = &c->items[i];
		if (i == c->value) {
			rrect(rx, ry + 2, rw, rh - 4, 4, nav ? C_NAV_SELECTED : C_ROW_SELECTED);
			rrect(rx, ry + rh / 2 - 8, 3, 16, 1, C_ACCENT);
		} else if (i == c->hover_row && u->hover == c->id) {
			rrect(rx, ry + 2, rw, rh - 4, 4, C_SUBTLE_HOV);
		}
		int tx = rx + 14;
		if (it->icon) {
			icon_at(it->icon, rx + 12, ry + (rh - UI_ICON_SIZE) / 2);
			tx = rx + 12 + UI_ICON_SIZE + 12;
		}
		int font = (i == c->value && nav) ? RITOS_FONT_BODY_BOLD : RITOS_FONT_BODY;
		int th = fb_font_height(font);
		int dw = 0;
		if (it->detail) {
			dw = fb_text_width(it->detail, RITOS_FONT_SMALL);
			int dh = fb_font_height(RITOS_FONT_SMALL);
			text_at(it->detail, rx + rw - 12 - dw, ry + (rh - dh) / 2, RITOS_FONT_SMALL, C_TEXT2);
		}
		clip_to(tx, ry, rw - (tx - rx) - dw - 24, rh);
		text_at(it->text ? it->text : "", tx, ry + (rh - th) / 2, font,
		        c->enabled ? C_TEXT : C_TEXT3);
		clip_to(c->x, c->y, c->w, c->h);
	}
	fb_clear_clip();
	scrollbar(c->x + c->w - 6, c->y + 6, c->h - 12, c->scroll, rows, c->count, 0);
	focus_ring(u, c, 6);
}

static void paint_progress(const control_t* c) {
	int y = c->y + c->h / 2 - 2;
	rrect(c->x, y, c->w, 4, 2, C_TRACK);
	int max = c->max > 0 ? c->max : 100;
	int v = c->value < 0 ? 0 : c->value > max ? max : c->value;
	int fw = (int)((uint32_t)c->w * (uint32_t)v / (uint32_t)max);
	if (fw > 0) rrect(c->x, y, fw < 4 ? 4 : fw, 4, 2, c->color ? c->color : C_ACCENT);
}

static void paint_toggle(const uiwin_t* u, const control_t* c) {
	int sy = c->y + (c->h - 20) / 2;
	int hover = u->hover == c->id;
	if (c->value) {
		rrect(c->x, sy, 40, 20, 10, hover ? C_ACCENT_HOVER : C_ACCENT);
		fb_fill_circle(c->x + 30, sy + 10 + g_oy, hover ? 7 : 6, C_ON_ACCENT);
	} else {
		rrect(c->x, sy, 40, 20, 10, hover ? C_TOGGLE_OFF_HOVER : C_TOGGLE_OFF);
		rstroke(c->x, sy, 40, 20, 10, C_TOGGLE_STROKE);
		fb_fill_circle(c->x + 10, sy + 10 + g_oy, hover ? 6 : 5, C_TOGGLE_KNOB);
	}
	if (c->text) {
		int th = fb_font_height(RITOS_FONT_BODY);
		text_at(c->text, c->x + 52, c->y + (c->h - th) / 2, RITOS_FONT_BODY,
		        c->enabled ? C_TEXT : C_TEXT3);
	}
	if (u->focus == c->id && u->focus_visible && u->focused)
		rstroke(c->x - 3, sy - 3, 46, 26, 13, C_FOCUS_OUTER);
}

static void paint_image(const uiwin_t* u, const control_t* c) {
	/* A chosen picture (value 1) gets an accent ring, a hovered one a
	 * soft ring: images double as picker tiles */
	if (c->value) {
		rrect(c->x - 4, c->y - 4, c->w + 8, c->h + 8, 8, C_ACCENT);
		rrect(c->x - 2, c->y - 2, c->w + 4, c->h + 4, 6, C_WINDOW);
	} else if (u->hover == c->id && (c->style & UI_STYLE_SUBTLE)) {
		rstroke(c->x - 3, c->y - 3, c->w + 6, c->h + 6, 7, C_TILE_HOVER);
	}
	if (!c->pixels || c->pw <= 0 || c->ph <= 0) return;
	int dw, dh;
	int cover = (c->style & UI_STYLE_COVER) != 0;
	int wider = c->pw * c->h > c->ph * c->w;    /* image wider than box */
	if (wider != cover) { dw = c->w; dh = c->ph * c->w / c->pw; }
	else                { dh = c->h; dw = c->pw * c->h / c->ph; }
	if (dw < 1) dw = 1;
	if (dh < 1) dh = 1;
	clip_to(c->x, c->y, c->w, c->h);
	fb_blit_argb_scaled(c->pixels, c->pw, c->ph, c->x + (c->w - dw) / 2,
	                    c->y + (c->h - dh) / 2 + g_oy, dw, dh);
	fb_clear_clip();
}

static void paint_control(uiwin_t* u, control_t* c) {
	switch (c->type) {
	case UI_LABEL:    paint_label(c); break;
	case UI_BUTTON:   paint_button(u, c); break;
	case UI_TEXTBOX:  paint_textbox(u, c); break;
	case UI_TEXTAREA: paint_textarea(u, c); break;
	case UI_LIST:     paint_list(u, c); break;
	case UI_PROGRESS: paint_progress(c); break;
	case UI_TOGGLE:   paint_toggle(u, c); break;
	case UI_IMAGE:    paint_image(u, c); break;
	case UI_CARD:
		rrect(c->x, c->y, c->w, c->h, RADIUS, c->color ? c->color : C_CARD);
		rstroke(c->x, c->y, c->w, c->h, RADIUS, C_CARD_STROKE);
		break;
	case UI_SEPARATOR:
		if (c->h > c->w) fb_fill_rect_blend(c->x, c->y + g_oy, 1, c->h, C_LINE);
		else fb_fill_rect_blend(c->x, c->y + g_oy, c->w, 1, C_LINE);
		break;
	case UI_CANVAS:
		if (c->color) rrect(c->x, c->y, c->w, c->h, 0, c->color);
		if (c->pixels) {
			clip_to(c->x, c->y, c->w, c->h);
			fb_blit_argb(c->pixels, c->x, c->y + g_oy, c->pw, c->ph);
			fb_clear_clip();
		}
		break;
	}
}

/* Caption glyphs: drawn with lines so they stay crisp at any size */
static void paint_caption(uiwin_t* u, int W, int maximized) {
	int buttons = u->kind == KIND_DIALOG ? 1
	            : (u->flags & UI_WINDOW_NO_MAXIMIZE) ? 2 : 3;
	for (int b = 0; b < buttons; b++) {
		int kind = b == 0 ? 3 : (b == 1 ? (buttons == 2 ? 1 : 2) : 1);   /* 3 close 2 max 1 min */
		int x = W - CAPTION_W * (b + 1);
		int hover = u->caption_hover == kind, press = u->caption_pressed == kind && hover;
		uint32_t ink = u->focused ? C_TEXT : C_TEXT2;
		if (kind == 3 && (hover || press)) {
			uint32_t bg = press ? C_CLOSE_PRESS : C_DANGER;
			if (!maximized) {
				/* follow the window's rounded top-right corner */
				fb_fill_rounded_rect(x, 0, CAPTION_W, TITLE_H, RADIUS, bg);
				fb_fill_rect(x, 0, CAPTION_W - RADIUS, TITLE_H, bg);
				fb_fill_rect(x, RADIUS, CAPTION_W, TITLE_H - RADIUS, bg);
			} else {
				fb_fill_rect(x, 0, CAPTION_W, TITLE_H, bg);
			}
			ink = 0xFFFFFFFFu;
		} else if (hover) {
			fb_fill_rect_blend(x, 0, CAPTION_W, TITLE_H, press ? C_SUBTLE_PRS : C_SUBTLE_HOV);
		}
		int cx = x + CAPTION_W / 2, cy = TITLE_H / 2;
		if (kind == 3) {
			fb_draw_line(cx - 5, cy - 5, cx + 5, cy + 5, 1, ink);
			fb_draw_line(cx + 5, cy - 5, cx - 5, cy + 5, 1, ink);
		} else if (kind == 2) {
			if (maximized) {
				fb_stroke_rounded_rect(cx - 5, cy - 3, 8, 8, 1, ink);
				fb_fill_rect_blend(cx - 3, cy - 5, 8, 1, ink);
				fb_fill_rect_blend(cx + 5, cy - 5, 1, 8, ink);
			} else {
				fb_stroke_rounded_rect(cx - 5, cy - 5, 10, 10, 2, ink);
			}
		} else {
			fb_fill_rect_blend(cx - 5, cy, 10, 1, ink);
		}
	}
}

static void paint_menu(uiwin_t* u, int W, int H) {
	fb_fill_rounded_rect(0, 0, W, H, RADIUS, C_MENU);
	fb_stroke_rounded_rect(0, 0, W, H, RADIUS, C_MENU_STROKE);
	int checks = 0;
	for (int i = 0; i < u->menu_count; i++) if (u->menu[i].flags & UI_MENU_CHECKED) checks = 1;
	int y = 4;
	for (int i = 0; i < u->menu_count; i++) {
		const ritos_menu_item* m = &u->menu[i];
		if (m->flags & UI_MENU_SEPARATOR) {
			fb_fill_rect_blend(1, y + MENU_SEP_H / 2, W - 2, 1, C_LINE);
			y += MENU_SEP_H;
			continue;
		}
		if (i == u->menu_hover && !(m->flags & UI_MENU_DISABLED))
			fb_fill_rounded_rect(4, y, W - 8, MENU_ROW_H, 4, C_SUBTLE_HOV);
		int tx = checks ? 36 : 16;
		if (m->flags & UI_MENU_CHECKED) {
			fb_draw_line(15, y + 16, 19, y + 20, 1, C_TEXT);
			fb_draw_line(19, y + 20, 26, y + 11, 1, C_TEXT);
		}
		int th = fb_font_height(RITOS_FONT_BODY);
		fb_draw_text(m->text ? m->text : "", tx, y + (MENU_ROW_H - th) / 2, RITOS_FONT_BODY,
		             (m->flags & UI_MENU_DISABLED) ? C_TEXT3 : C_TEXT);
		y += MENU_ROW_H;
	}
}

static void render(uiwin_t* u) {
	uint32_t* px; int W, H;
	u->dirty = 0;
	u->urgent = 0;
	if (!ws_surface(u->window, &px, &W, &H)) return;
	int maximized = (ws_window_flags(u->window) & RITOS_WINDOW_MAXIMIZED) != 0;
	fb_target_set(px, W, H, 0, 0);
	fb_clear(0);
	g_oy = 0;
	if (u->kind == KIND_MENU) {
		paint_menu(u, W, H);
	} else {
		int r = maximized ? 0 : RADIUS;
		fb_fill_rounded_rect(0, 0, W, H, r, C_WINDOW);
		/* Title bar */
		int tx = 14;
		if (u->has_icon) {
			fb_blit_argb(u->icon, 14, (TITLE_H - 16) / 2, 16, 16);
			tx = 42;
		}
		int th = fb_font_height(RITOS_FONT_TITLE);
		fb_set_clip(tx, 0, W - CAPTION_W * 3 - 8, TITLE_H);
		fb_draw_text(u->title, tx, (TITLE_H - th) / 2, RITOS_FONT_TITLE,
		             u->focused ? C_TEXT : C_TEXT2);
		fb_clear_clip();
		paint_caption(u, W, maximized);
		/* Controls */
		g_oy = TITLE_H;
		fb_set_clip(0, TITLE_H, W, H);
		for (int i = 0; i < UI_MAX_CONTROLS; i++) {
			control_t* c = &u->controls[i];
			if (c->used && c->visible) {
				paint_control(u, c);
				fb_set_clip(0, TITLE_H, W, H);
			}
		}
		fb_clear_clip();
		g_oy = 0;
		if (!maximized) fb_stroke_rounded_rect(0, 0, W, H, r, C_BORDER);
	}
	fb_target_reset();
	ws_present(u->window, 0, 0, 0, 0);
}

static void show_now(uiwin_t* u) {
	u->pending_show = 0;
	if (u->dirty) render(u);
	ws_action(u->window, RITOS_WINDOW_SHOW);
}

/* Compositor: draw what has settled, show windows whose program is slow */
void ui_render_pending(void) {
	uint32_t now = timer_milliseconds();
	for (int i = 0; i < UI_MAX_WINDOWS; i++) {
		uiwin_t* u = &g_ui[i];
		if (!u->used) continue;
		if (u->pending_show) {
			if ((int32_t)(now - u->show_deadline) >= 0) show_now(u);
			continue;
		}
		/* Menus, dialogs and input feedback are drawn at once */
		if (u->dirty && (u->urgent || u->kind != KIND_APP || now - u->dirty_since >= SETTLE_MS))
			render(u);
	}
}

/* The program asked for its next event: everything it changed is done */
void ui_program_idle(int pid) {
	for (int i = 0; i < UI_MAX_WINDOWS; i++) {
		uiwin_t* u = &g_ui[i];
		if (!u->used || u->pid != pid) continue;
		if (u->pending_show) show_now(u);
		else if (u->dirty) render(u);
	}
}

/* ── Window bookkeeping ───────────────────────────────────────────────── */

static uiwin_t* slot(void) {
	for (int i = 0; i < UI_MAX_WINDOWS; i++)
		if (!g_ui[i].used) {
			memset(&g_ui[i], 0, sizeof(uiwin_t));
			return &g_ui[i];
		}
	return 0;
}

/* The program's own icon (from its .rbx), shrunk to 16x16 */
static void load_icon(uiwin_t* u) {
	char path[64];
	if (!process_program_path(u->pid, path, sizeof(path))) return;
	int len = 0;
	const char* data = kernel_vfs_data(path, &len);
	if (!data || len < (int)sizeof(rbx_header_t)) return;
	const rbx_header_t* h = (const rbx_header_t*)data;
	if (h->icon_size != RBX_ICON_BYTES || h->icon_offset + h->icon_size > (uint32_t)len) return;
	const uint32_t* src = (const uint32_t*)(data + h->icon_offset);
	const int f = RBX_ICON_DIM / 16;
	for (int y = 0; y < 16; y++)
		for (int x = 0; x < 16; x++) {
			uint32_t a = 0, r = 0, g = 0, b = 0;
			for (int dy = 0; dy < f; dy++)
				for (int dx = 0; dx < f; dx++) {
					uint32_t p = src[(y * f + dy) * RBX_ICON_DIM + x * f + dx];
					uint32_t pa = p >> 24;
					a += pa;
					r += ((p >> 16) & 0xFF) * pa;
					g += ((p >> 8) & 0xFF) * pa;
					b += (p & 0xFF) * pa;
				}
			uint32_t out = 0;
			if (a) out = ((a / (f * f)) << 24) | ((r / a) << 16) | ((g / a) << 8) | (b / a);
			u->icon[y * 16 + x] = out;
		}
	u->has_icon = 1;
}

static uiwin_t* new_window(int pid, int kind, const char* title, int x, int y,
                           int w, int h, int layer, uint32_t wflags) {
	uiwin_t* u = slot();
	if (!u) return 0;
	u->controls = (control_t*)kmalloc(sizeof(control_t) * UI_MAX_CONTROLS);
	if (!u->controls) { debug_log("ui: out of kernel heap for controls\n"); return 0; }
	memset(u->controls, 0, sizeof(control_t) * UI_MAX_CONTROLS);
	u->pid = pid;
	u->kind = kind;
	u->menu_hover = -1;
	copy_text(u->title, title, sizeof(u->title));

	ritos_window_spec spec;
	spec.x = x; spec.y = y; spec.width = w; spec.height = h;
	spec.layer = layer;
	spec.flags = wflags;
	spec.title = u->title;
	u->used = 1;
	u->window = ws_create(pid, &spec, RITOS_WINDOW_UI | (kind == KIND_MENU ? 0 : RITOS_WINDOW_DECORATED));
	if (u->window < 0) {
		debug_log("ui: window could not be created (free frames ");
		debug_log_decimal(pmm_free_bytes() / 1024);
		debug_log(" KiB)\n");
		kfree(u->controls);
		memset(u, 0, sizeof(*u));
		return 0;
	}
	u->focused = ws_focused_window() == u->window;
	u->dirty = 1;
	return u;
}

int ui_window_create(const char* title, int width, int height, uint32_t flags) {
	int pid = scheduler_current_pid();
	if (!pid) return -1;
	int sw = fb_screen_width(), sh = fb_screen_height();
	if (width < 160) width = 160;
	if (height < 60) height = 60;
	if (width > sw) width = sw;
	if (height > sh - 48 - TITLE_H) height = sh - 48 - TITLE_H;
	/* Cascade new windows from the upper left */
	int step = g_cascade++ % 8;
	int x = 140 + step * 36, y = 60 + step * 32;
	if (x + width > sw) x = sw - width;
	if (y + height + TITLE_H > sh - 48) y = sh - 48 - height - TITLE_H;
	if (x < 0) x = 0;
	if (y < 0) y = 0;

	/* The window appears when the program has built it and waits for
	 * events, so it opens complete instead of filling in on screen */
	uint32_t wflags = RITOS_WINDOW_SHADOW;
	if (flags & UI_WINDOW_RESIZABLE) wflags |= RITOS_WINDOW_RESIZABLE;
	uiwin_t* u = new_window(pid, KIND_APP, title, x, y, width, height + TITLE_H,
	                        RITOS_LAYER_NORMAL, wflags);
	if (!u) return -1;
	u->flags = flags;
	if (!(flags & UI_WINDOW_RESIZABLE)) u->flags |= UI_WINDOW_NO_MAXIMIZE;
	if (!(flags & UI_WINDOW_HIDDEN)) {
		u->pending_show = 1;
		u->show_deadline = timer_milliseconds() + SHOW_DEADLINE_MS;
	}
	load_icon(u);
	return u->window;
}

void ui_window_gone(int window) {
	uiwin_t* u = find(window);
	if (!u) return;
	for (int i = 0; i < UI_MAX_CONTROLS; i++)
		if (u->controls[i].used) control_free(&u->controls[i]);
	kfree(u->controls);
	if (u->menu) {
		for (int i = 0; i < u->menu_count; i++) if (u->menu[i].text) kfree((void*)u->menu[i].text);
		kfree(u->menu);
	}
	memset(u, 0, sizeof(*u));
}

/* ── Controls (program interface) ─────────────────────────────────────── */

int ui_create(int window, int type, int x, int y, int w, int h, const char* text) {
	uiwin_t* u = mine(window);
	if (!u || u->kind == KIND_MENU || type < UI_LABEL || type > UI_SEPARATOR) return -1;
	control_t* c = 0;
	for (int i = 0; i < UI_MAX_CONTROLS; i++)
		if (!u->controls[i].used) { c = &u->controls[i]; break; }
	if (!c) return -1;
	memset(c, 0, sizeof(*c));
	if (w < 0) w = 0;
	if (h < 0) h = 0;
	c->used = 1;
	c->id = ++u->next_control;
	c->type = type;
	c->bx = x; c->by = y; c->bw = w; c->bh = h;
	client_size(u, &c->base_cw, &c->base_ch);
	c->anchor = UI_ANCHOR_LEFT | UI_ANCHOR_TOP;
	c->visible = c->enabled = 1;
	c->max = 100;
	c->value = type == UI_LIST ? -1 : 0;
	c->sel = -1;
	c->hover_row = -1;
	if (type == UI_TEXTBOX || type == UI_TEXTAREA) {
		if (text && text[0]) c->hint = str_dup(text);
		text_set(c, "");
	} else if (text) {
		text_set(c, text);
	}
	place(c, c->base_cw, c->base_ch);
	dirty(u);
	return c->id;
}

void ui_destroy(int window, int id) {
	uiwin_t* u = mine(window);
	control_t* c = control(u, id);
	if (!c) return;
	if (u->focus == id) u->focus = 0;
	if (u->hover == id) u->hover = 0;
	if (u->pressed == id) u->pressed = 0;
	control_free(c);
	dirty(u);
}

static void notify(uiwin_t* u, uint32_t type, control_t* c) {
	ws_push(u->window, type, c->id, c->value, 0, 0);
}

int ui_set(int window, int id, int property, int value) {
	uiwin_t* u = mine(window);
	control_t* c = control(u, id);
	if (!c) return 0;
	int relayout = 0;
	switch (property) {
	case UI_PROP_VALUE:
		if (c->type == UI_LIST) {
			if (value < -1) value = -1;
			if (value >= c->count) value = c->count - 1;
			c->value = value;
			list_follow(c);
		} else {
			c->value = value;
		}
		break;
	case UI_PROP_STYLE:   c->style = (uint32_t)value; break;
	case UI_PROP_ANCHOR:  c->anchor = (uint32_t)value; relayout = 1; break;
	case UI_PROP_VISIBLE: c->visible = value != 0; break;
	case UI_PROP_ENABLED: c->enabled = value != 0; break;
	case UI_PROP_FOCUS:
		if (value && focusable(c)) u->focus = c->id;
		else if (!value && u->focus == c->id) u->focus = 0;
		break;
	case UI_PROP_X:      c->bx = value; c->base_cw = 0; relayout = 2; break;
	case UI_PROP_Y:      c->by = value; relayout = 2; break;
	case UI_PROP_WIDTH:  c->bw = value < 0 ? 0 : value; relayout = 2; break;
	case UI_PROP_HEIGHT: c->bh = value < 0 ? 0 : value; relayout = 2; break;
	case UI_PROP_MAX:    c->max = value; break;
	case UI_PROP_COLOR:  c->color = (uint32_t)value; break;
	case UI_PROP_SCROLL: c->scroll = value < 0 ? 0 : value; break;
	case UI_PROP_CARET:
		if (c->text) {
			c->caret = value < 0 ? 0 : value > c->len ? c->len : value;
			if (c->type == UI_TEXTAREA) textarea_follow_caret(c);
		}
		break;
	case UI_PROP_CLEAR:
		if (c->type == UI_LIST) {
			for (int i = 0; i < c->count; i++) {
				if (c->items[i].text) kfree(c->items[i].text);
				if (c->items[i].detail) kfree(c->items[i].detail);
			}
			c->count = 0; c->value = -1; c->scroll = 0; c->hover_row = -1;
		} else {
			text_set(c, ""); c->caret = 0; c->scroll = 0;
		}
		break;
	default: return 0;
	}
	if (relayout) {
		/* A moved control keeps its new spot relative to the current size */
		int cw, ch;
		client_size(u, &cw, &ch);
		c->base_cw = cw; c->base_ch = ch;
		place(c, cw, ch);
	}
	dirty(u);
	return 1;
}

int ui_get(int window, int id, int property) {
	uiwin_t* u = mine(window);
	control_t* c = control(u, id);
	if (!c) return 0;
	switch (property) {
	case UI_PROP_VALUE:   return c->value;
	case UI_PROP_STYLE:   return (int)c->style;
	case UI_PROP_ANCHOR:  return (int)c->anchor;
	case UI_PROP_VISIBLE: return c->visible;
	case UI_PROP_ENABLED: return c->enabled;
	case UI_PROP_FOCUS:   return u->focus == c->id;
	case UI_PROP_X:       return c->x;
	case UI_PROP_Y:       return c->y;
	case UI_PROP_WIDTH:   return c->w;
	case UI_PROP_HEIGHT:  return c->h;
	case UI_PROP_MAX:     return c->max;
	case UI_PROP_COUNT:   return c->type == UI_LIST ? c->count : c->len;
	case UI_PROP_SCROLL:  return c->scroll;
	case UI_PROP_COLOR:   return (int)c->color;
	case UI_PROP_CARET:   return c->caret;
	}
	return 0;
}

int ui_set_text(int window, int id, const char* text) {
	uiwin_t* u = mine(window);
	if (!u) return 0;
	if (id == 0) {                                   /* the window title */
		copy_text(u->title, text, sizeof(u->title));
		window_set_title(window, u->title);
		dirty(u);
		return 1;
	}
	control_t* c = control(u, id);
	if (!c) return 0;
	text_set(c, text ? text : "");
	if (c->type == UI_TEXTBOX || c->type == UI_TEXTAREA) {
		c->caret = c->len;
		if (c->type == UI_TEXTAREA) {
			c->caret = 0;
			c->scroll = 0;
		}
	}
	dirty(u);
	return 1;
}

int ui_append_text(int window, int id, const char* text) {
	uiwin_t* u = mine(window);
	control_t* c = control(u, id);
	if (!c || !text) return 0;
	int n = str_len(text);
	int at_end = c->caret == c->len;
	/* Drop the oldest lines when a text area would overflow */
	if (c->len + n > text_limit(c)) {
		int cut = c->len + n - text_limit(c) + text_limit(c) / 4;
		while (cut < c->len && c->text[cut] != '\n') cut++;
		if (cut < c->len) cut++;
		text_erase(c, 0, cut);
	}
	int keep = c->caret;
	c->caret = c->len;
	text_insert(c, text, n);
	if (!at_end) c->caret = keep < c->len ? keep : c->len;
	if (c->type == UI_TEXTAREA) {
		/* follow the output like a terminal */
		int rows = textarea_rows(c), total = line_count(c);
		c->scroll = total > rows ? total - rows : 0;
	}
	dirty(u);
	return 1;
}

int ui_get_text(int window, int id, char* out, int max) {
	uiwin_t* u = mine(window);
	if (!u || !out || max <= 0) return 0;
	if (id == 0) {
		copy_text(out, u->title, max);
		return str_len(out);
	}
	control_t* c = control(u, id);
	if (!c) { out[0] = '\0'; return 0; }
	int n = c->len < max - 1 ? c->len : max - 1;
	if (n > 0) memcpy(out, c->text, (size_t)n);
	out[n < 0 ? 0 : n] = '\0';
	return n;
}

int ui_list_add(int window, int id, const char* text, const char* detail, int icon) {
	uiwin_t* u = mine(window);
	control_t* c = control(u, id);
	if (!c || c->type != UI_LIST) return -1;
	if (c->count == c->items_cap) {
		int cap = c->items_cap ? c->items_cap * 2 : 16;
		list_item_t* n = (list_item_t*)kmalloc(sizeof(list_item_t) * (size_t)cap);
		if (!n) return -1;
		if (c->items) {
			memcpy(n, c->items, sizeof(list_item_t) * (size_t)c->count);
			kfree(c->items);
		}
		c->items = n;
		c->items_cap = cap;
	}
	list_item_t* it = &c->items[c->count];
	it->text = str_dup(text ? text : "");
	it->detail = (detail && detail[0]) ? str_dup(detail) : 0;
	it->icon = (icon >= 0 && icon <= UI_ICON_COUNT) ? icon : 0;
	dirty(u);
	return c->count++;
}

int ui_set_image(int window, int id, const uint32_t* argb, int w, int h) {
	uiwin_t* u = mine(window);
	control_t* c = control(u, id);
	if (!c || c->type != UI_IMAGE) return 0;
	pixels_free(c);
	if (!argb || w <= 0 || h <= 0 || w > 4096 || h > 4096) { dirty(u); return 1; }
	uint32_t frames;
	uint32_t* p = pixels_alloc(w, h, &frames);
	if (!p) return 0;
	memcpy(p, argb, (size_t)w * h * 4);
	c->pixels = p; c->frames = frames; c->pw = w; c->ph = h;
	dirty(u);
	return 1;
}

/* ── Canvases ─────────────────────────────────────────────────────────── */

int ui_canvas_begin(int window, int id) {
	uiwin_t* u = mine(window);
	control_t* c = control(u, id);
	if (!c || c->type != UI_CANVAS || !c->pixels) return 0;
	process_set_paint_target(window, 0, 0);
	process_set_paint_control(id);
	return 1;
}

void ui_canvas_end(int window, int id) {
	uiwin_t* u = mine(window);
	(void)id;
	process_set_paint_target(0, 0, 0);
	process_set_paint_control(0);
	dirty(u);
}

int ui_canvas_target(int window, int id, uint32_t** pixels, int* w, int* h) {
	uiwin_t* u = mine(window);
	control_t* c = control(u, id);
	if (!c || c->type != UI_CANVAS || !c->pixels) return 0;
	*pixels = c->pixels; *w = c->pw; *h = c->ph;
	return 1;
}

/* ── Menus ────────────────────────────────────────────────────────────── */

static int menu_height(const uiwin_t* m) {
	int h = 8;
	for (int i = 0; i < m->menu_count; i++)
		h += (m->menu[i].flags & UI_MENU_SEPARATOR) ? MENU_SEP_H : MENU_ROW_H;
	return h;
}

static int menu_item_at(const uiwin_t* m, int y) {
	int top = 4;
	for (int i = 0; i < m->menu_count; i++) {
		int h = (m->menu[i].flags & UI_MENU_SEPARATOR) ? MENU_SEP_H : MENU_ROW_H;
		if (y >= top && y < top + h)
			return (m->menu[i].flags & (UI_MENU_SEPARATOR | UI_MENU_DISABLED)) ? -1 : i;
		top += h;
	}
	return -1;
}

static int open_menu(int pid, int parent, int system_target, const ritos_menu_item* items,
                     int count, int sx, int sy) {
	if (count <= 0) return -1;
	if (count > 24) count = 24;
	ritos_menu_item* copy = (ritos_menu_item*)kmalloc(sizeof(ritos_menu_item) * (size_t)count);
	if (!copy) return -1;
	int widest = 0, checks = 0;
	for (int i = 0; i < count; i++) {
		copy[i].id = items[i].id;
		copy[i].flags = items[i].flags;
		copy[i].text = items[i].text ? str_dup(items[i].text) : 0;
		if (copy[i].text) {
			int w = fb_text_width(copy[i].text, RITOS_FONT_BODY);
			if (w > widest) widest = w;
		}
		if (items[i].flags & UI_MENU_CHECKED) checks = 1;
	}
	int w = widest + (checks ? 36 : 16) + 40;
	if (w < 200) w = 200;
	uiwin_t tmp;
	tmp.menu = copy; tmp.menu_count = count;
	int h = menu_height(&tmp);

	int scr_w = fb_screen_width(), scr_h = fb_screen_height();
	if (sx + w > scr_w - 4) sx = sx - w;
	if (sy + h > scr_h - 4) sy = sy - h;
	if (sx < 4) sx = 4;
	if (sy < 4) sy = 4;

	uiwin_t* m = new_window(pid, KIND_MENU, "Menu", sx, sy, w, h, RITOS_LAYER_POPUP,
	                        RITOS_WINDOW_SHADOW);
	if (!m) {
		for (int i = 0; i < count; i++) if (copy[i].text) kfree((void*)copy[i].text);
		kfree(copy);
		return -1;
	}
	m->menu = copy;
	m->menu_count = count;
	m->parent = parent;
	m->system_target = system_target;
	render(m);
	ws_action(m->window, RITOS_WINDOW_SHOW);
	return m->window;
}

int ui_menu(int window, const ritos_menu_item* items, int count, int x, int y) {
	int pid = scheduler_current_pid();
	if (!pid || !items || ws_window_pid(window) != pid) return -1;
	int sx, sy;
	if (x < 0 || y < 0) {
		ws_pointer(&sx, &sy, 0);
	} else {
		int wx, wy, ww, wh;
		ws_window_rect(window, &wx, &wy, &ww, &wh);
		uiwin_t* u = find(window);
		sx = wx + x;
		sy = wy + y + (u ? client_top(u) : 0);
	}
	return open_menu(pid, window, 0, items, count, sx, sy);
}

static void close_menu(uiwin_t* m) {
	ws_destroy(m->window);       /* ui_window_gone cleans up */
}

static void menu_choose(uiwin_t* m, int index) {
	int id = m->menu[index].id, target = m->system_target, parent = m->parent;
	close_menu(m);
	if (target) {
		switch (id) {
		case 1: ws_action(target, RITOS_WINDOW_RESTORE); break;
		case 2: ws_action(target, RITOS_WINDOW_MINIMIZE); break;
		case 3: ws_action(target, RITOS_WINDOW_MAXIMIZE); break;
		case 4: ws_push(target, RITOS_EVENT_CLOSE, 0, 0, 0, 0); break;
		}
	} else {
		ws_push(parent, UI_EVENT_MENU, id, 0, 0, 0);
	}
}

static void system_menu(uiwin_t* u, int sx, int sy) {
	int maximized = (ws_window_flags(u->window) & RITOS_WINDOW_MAXIMIZED) != 0;
	int can_max = !(u->flags & UI_WINDOW_NO_MAXIMIZE) && u->kind == KIND_APP;
	ritos_menu_item items[5] = {
		{ "Restore",  1, maximized ? 0u : UI_MENU_DISABLED },
		{ "Minimize", 2, u->kind == KIND_APP ? 0u : UI_MENU_DISABLED },
		{ "Maximize", 3, (can_max && !maximized) ? 0u : UI_MENU_DISABLED },
		{ 0,          0, UI_MENU_SEPARATOR },
		{ "Close",    4, 0 },
	};
	open_menu(u->pid, u->window, u->window, items, 5, sx, sy);
}

/* ── Dialogs ──────────────────────────────────────────────────────────── */

static int g_dialog_serial = 1;

int ui_dialog(int window, const char* title, const char* text, const char* buttons) {
	int pid = scheduler_current_pid();
	if (!pid || ws_window_pid(window) != pid) return -1;
	const int W = 440;
	/* Measure the wrapped message */
	control_t probe;
	memset(&probe, 0, sizeof(probe));
	probe.type = UI_LABEL; probe.style = UI_TEXT_WRAP; probe.w = W - 48;
	text_set(&probe, text ? text : "");
	int lines = 1, lh = fb_font_height(RITOS_FONT_BODY);
	{
		int i = 0;
		while (i < probe.len) {
			int end = i;
			while (end < probe.len && probe.text[end] != '\n') end++;
			int wpx = slice_width(probe.text, i, end, RITOS_FONT_BODY);
			lines += wpx / probe.w + (end < probe.len ? 1 : 0);
			i = end + 1;
		}
	}
	if (probe.text) kfree(probe.text);
	int text_h = lines * lh + 8;
	int H = 24 + text_h + 24 + 32 + 24;

	int px, py, pw, ph;
	ws_window_rect(window, &px, &py, &pw, &ph);
	int x = px + (pw - W) / 2, y = py + (ph - (H + TITLE_H)) / 2;
	if (x < 0) x = 0;
	if (y < 0) y = 0;
	uiwin_t* d = new_window(pid, KIND_DIALOG, title ? title : "", x, y, W, H + TITLE_H,
	                        RITOS_LAYER_NORMAL, RITOS_WINDOW_SHADOW | RITOS_WINDOW_VISIBLE);
	if (!d) return -1;
	d->flags = UI_WINDOW_NO_MAXIMIZE;
	d->parent = window;
	d->system_target = g_dialog_serial++;            /* dialog id */
	load_icon(d);

	/* Message, then the buttons right-aligned, the first one accented */
	control_t* c = &d->controls[0];
	c->used = 1; c->id = ++d->next_control; c->type = UI_LABEL; c->style = UI_TEXT_WRAP;
	c->bx = 24; c->by = 20; c->bw = W - 48; c->bh = text_h;
	c->base_cw = W; c->base_ch = H; c->visible = c->enabled = 1;
	c->anchor = UI_ANCHOR_LEFT | UI_ANCHOR_TOP;
	text_set(c, text ? text : "");
	place(c, W, H);

	const char* names[4]; int lens[4]; int n = 0;
	const char* s = (buttons && buttons[0]) ? buttons : "OK";
	while (*s && n < 4) {
		names[n] = s;
		int l = 0;
		while (s[l] && s[l] != '|') l++;
		lens[n++] = l;
		s += l;
		if (*s == '|') s++;
	}
	int bx = W - 24;
	for (int i = n - 1; i >= 0; i--) {
		char label[32];
		int l = lens[i] < 31 ? lens[i] : 31;
		memcpy(label, names[i], (size_t)l);
		label[l] = '\0';
		int bw = fb_text_width(label, RITOS_FONT_BODY) + 40;
		if (bw < 96) bw = 96;
		bx -= bw;
		control_t* b = &d->controls[1 + i];
		b->used = 1; b->id = ++d->next_control; b->type = UI_BUTTON;
		b->style = i == 0 ? UI_STYLE_ACCENT : 0;
		b->bx = bx; b->by = H - 24 - 32; b->bw = bw; b->bh = 32;
		b->base_cw = W; b->base_ch = H; b->visible = b->enabled = 1;
		b->anchor = UI_ANCHOR_LEFT | UI_ANCHOR_TOP;
		text_set(b, label);
		place(b, W, H);
		d->dialog_buttons[i] = b->id;
		bx -= 8;
	}
	d->dialog_button_count = n;
	d->focus = d->dialog_buttons[0];
	dirty(d);
	return d->system_target;
}

static void dialog_answer(uiwin_t* d, int index) {
	ws_push(d->parent, UI_EVENT_DIALOG, index, d->system_target, 0, 0);
	ws_destroy(d->window);
}

/* ── Input ────────────────────────────────────────────────────────────── */

static int caption_at(const uiwin_t* u, int x, int y) {
	if (u->kind == KIND_MENU || y < 0 || y >= TITLE_H) return 0;
	int W, xx, yy, H;
	ws_window_rect(u->window, &xx, &yy, &W, &H);
	int buttons = u->kind == KIND_DIALOG ? 1 : (u->flags & UI_WINDOW_NO_MAXIMIZE) ? 2 : 3;
	int b = (W - 1 - x) / CAPTION_W;
	if (x < W - CAPTION_W * buttons) return 0;
	if (b == 0) return 3;
	if (b == 1) return buttons == 2 ? 1 : 2;
	return 1;
}

static control_t* control_at(uiwin_t* u, int x, int y) {
	for (int i = UI_MAX_CONTROLS - 1; i >= 0; i--) {
		control_t* c = &u->controls[i];
		if (!c->used || !interactive(c)) continue;
		if (x >= c->x && x < c->x + c->w && y >= c->y && y < c->y + c->h) return c;
	}
	return 0;
}

static void set_hover(uiwin_t* u, int id) {
	if (u->hover != id) { u->hover = id; dirty(u); }
}

static int textarea_offset_at(control_t* c, int x, int y) {
	int font = (c->style & 0xF) ? font_for(c->style) : RITOS_FONT_BODY;
	int line = c->scroll + (y - c->y - 8) / textarea_line_h(c);
	if (line < 0) line = 0;
	int start = line_start(c, line);
	if (start < 0) return c->len;
	int end = line_end(c, start);
	int target = x - c->x - 12;
	int at = start;
	while (at < end) {
		int nx = next_char(c, at);
		int mid = (slice_width(c->text, start, at, font) + slice_width(c->text, start, nx, font)) / 2;
		if (mid > target) break;
		at = nx;
	}
	return at;
}

static int textbox_offset_at(control_t* c, int x) {
	int font = (c->style & 0xF) ? font_for(c->style) : RITOS_FONT_BODY;
	int target = x - c->x - 11 + c->scroll;
	int at = 0;
	while (at < c->len) {
		int nx = next_char(c, at);
		int mid = (slice_width(c->text, 0, at, font) + slice_width(c->text, 0, nx, font)) / 2;
		if (mid > target) break;
		at = nx;
	}
	return at;
}

static int scroll_total(const control_t* c) {
	return c->type == UI_LIST ? c->count : line_count(c);
}

static int scroll_visible(const control_t* c) {
	return c->type == UI_LIST ? list_rows(c) : textarea_rows(c);
}

static void scroll_by(control_t* c, int delta) {
	int max = scroll_total(c) - scroll_visible(c);
	if (max < 0) max = 0;
	c->scroll += delta;
	if (c->scroll > max) c->scroll = max;
	if (c->scroll < 0) c->scroll = 0;
}

static void scroll_to_pointer(control_t* c, int y) {
	int total = scroll_total(c), visible = scroll_visible(c);
	if (total <= visible) return;
	int h = c->h - 12;
	int pos = y - c->y - 6;
	c->scroll = pos * (total - visible) / (h > 0 ? h : 1);
	scroll_by(c, 0);
}

static void click_control(uiwin_t* u, control_t* c) {
	if (u->kind == KIND_DIALOG) {
		for (int i = 0; i < u->dialog_button_count; i++)
			if (u->dialog_buttons[i] == c->id) { dialog_answer(u, i); return; }
		return;
	}
	notify(u, UI_EVENT_CLICK, c);
}

void ui_pointer(int window, int x, int y, uint8_t buttons, uint8_t pressed,
                uint8_t released, int moved) {
	uiwin_t* u = find(window);
	if (!u) return;

	if (u->kind == KIND_MENU) {
		int i = menu_item_at(u, y);
		if (i != u->menu_hover) { u->menu_hover = i; dirty(u); }
		if (released & 1 && i >= 0) menu_choose(u, i);
		return;
	}

	int cy = y - TITLE_H;                             /* client y */
	int cap = caption_at(u, x, y);
	if (cap != u->caption_hover && !u->pressed) { u->caption_hover = cap; dirty(u); }

	/* A captured control follows the pointer while the button is held */
	control_t* pc = control(u, u->pressed);
	if (pc && moved) {
		if (u->scroll_drag) {
			scroll_to_pointer(pc, cy);
			dirty(u);
		} else if (pc->type == UI_CANVAS) {
			ws_push(u->window, UI_EVENT_POINTER_MOVE, x - pc->x, cy - pc->y, buttons, (uint32_t)pc->id);
		} else if (pc->type == UI_TEXTAREA) {
			pc->caret = textarea_offset_at(pc, x, cy);
			dirty(u);
		} else if (pc->type == UI_TEXTBOX) {
			pc->caret = textbox_offset_at(pc, x);
			dirty(u);
		} else {
			control_t* over = control_at(u, x, cy);
			set_hover(u, over ? over->id : 0);
		}
	}

	if (pressed) {
		u->focus_visible = 0;
		if (pressed & 1 && cap) {
			u->caption_pressed = cap;
			dirty(u);
			return;
		}
		if (y < TITLE_H) {
			if (pressed & 2) {                           /* window menu */
				int wx, wy, ww, wh;
				ws_window_rect(u->window, &wx, &wy, &ww, &wh);
				system_menu(u, wx + x, wy + y);
				return;
			}
			uint32_t now = timer_milliseconds();
			int resizable = u->kind == KIND_APP && !(u->flags & UI_WINDOW_NO_MAXIMIZE);
			if (resizable && now - u->last_title_click < DOUBLE_CLICK_MS) {
				u->last_title_click = 0;
				int maxed = (ws_window_flags(u->window) & RITOS_WINDOW_MAXIMIZED) != 0;
				ws_action(u->window, maxed ? RITOS_WINDOW_RESTORE : RITOS_WINDOW_MAXIMIZE);
				return;
			}
			u->last_title_click = now;
			ws_begin_move(u->window);
			return;
		}
		control_t* c = control_at(u, x, cy);
		if (!c) {
			if (u->focus) { u->focus = 0; dirty(u); }
			return;
		}
		if (focusable(c) && u->focus != c->id) { u->focus = c->id; dirty(u); }
		if (!(pressed & 1)) {
			if (c->type == UI_CANVAS) {
				ws_push(u->window, UI_EVENT_POINTER_DOWN, x - c->x, cy - c->y, buttons, (uint32_t)c->id);
			} else if (pressed & 2) {
				/* Right click: lists select the row under the pointer first */
				int row = -1;
				if (c->type == UI_LIST) {
					row = c->scroll + (cy - c->y - 4) / list_row_h(c);
					if (row < 0 || row >= c->count) row = -1;
					else if (row != c->value) { c->value = row; notify(u, UI_EVENT_CHANGE, c); }
				}
				ws_push(u->window, UI_EVENT_CONTEXT, c->id, row, buttons, 0);
				dirty(u);
			}
			return;
		}
		u->pressed = c->id;
		u->scroll_drag = 0;
		g_caret_on = 1;
		int in_bar = x >= c->x + c->w - SCROLLBAR_ZONE &&
		             (c->type == UI_LIST || c->type == UI_TEXTAREA) &&
		             scroll_total(c) > scroll_visible(c);
		if (in_bar) {
			u->scroll_drag = 1;
			scroll_to_pointer(c, cy);
		} else if (c->type == UI_TEXTBOX) {
			c->caret = textbox_offset_at(c, x);
			c->sel = c->caret;             /* dragging selects from here */
		} else if (c->type == UI_TEXTAREA) {
			c->caret = textarea_offset_at(c, x, cy);
			c->sel = c->caret;
		} else if (c->type == UI_LIST) {
			int row = c->scroll + (cy - c->y - 4) / list_row_h(c);
			if (row >= 0 && row < c->count) {
				uint32_t now = timer_milliseconds();
				int again = row == u->last_list_row && now - u->last_list_click < DOUBLE_CLICK_MS;
				u->last_list_click = now;
				u->last_list_row = row;
				if (row != c->value) { c->value = row; notify(u, UI_EVENT_CHANGE, c); }
				if (again) notify(u, UI_EVENT_SUBMIT, c);
			}
		} else if (c->type == UI_CANVAS) {
			ws_push(u->window, UI_EVENT_POINTER_DOWN, x - c->x, cy - c->y, buttons, (uint32_t)c->id);
		}
		dirty(u);
		return;
	}

	if (released) {
		if (u->caption_pressed) {
			int was = u->caption_pressed;
			u->caption_pressed = 0;
			dirty(u);
			if (released & 1 && was == cap) {
				if (was == 1) ws_action(u->window, RITOS_WINDOW_MINIMIZE);
				else if (was == 2) {
					int maxed = (ws_window_flags(u->window) & RITOS_WINDOW_MAXIMIZED) != 0;
					ws_action(u->window, maxed ? RITOS_WINDOW_RESTORE : RITOS_WINDOW_MAXIMIZE);
				} else if (u->kind == KIND_DIALOG) {
					dialog_answer(u, -1);
				} else {
					/* Ask the program to close; a second click on a program
					 * that did not answer ends it */
					uint32_t now = timer_milliseconds();
					if (u->close_requested && now - u->close_requested > 3000) {
						process_terminate(u->pid);
						return;
					}
					if (!u->close_requested) u->close_requested = now;
					ws_push(u->window, RITOS_EVENT_CLOSE, 0, 0, 0, 0);
				}
			}
			return;
		}
		control_t* c = control(u, u->pressed);
		u->pressed = 0;
		if (c && !u->scroll_drag) {
			int inside = x >= c->x && x < c->x + c->w && cy >= c->y && cy < c->y + c->h;
			if (c->type == UI_CANVAS) {
				ws_push(u->window, UI_EVENT_POINTER_UP, x - c->x, cy - c->y, buttons, (uint32_t)c->id);
			} else if (inside && (c->type == UI_BUTTON || c->type == UI_IMAGE)) {
				click_control(u, c);
			} else if (inside && c->type == UI_TOGGLE) {
				c->value = !c->value;
				notify(u, UI_EVENT_CHANGE, c);
			}
		}
		u->scroll_drag = 0;
		dirty(u);
		return;
	}

	if (moved && !pc) {
		control_t* c = control_at(u, x, cy);
		set_hover(u, c ? c->id : 0);
		if (c && c->type == UI_LIST) {
			int row = c->scroll + (cy - c->y - 4) / list_row_h(c);
			if (row >= c->count) row = -1;
			if (row != c->hover_row) { c->hover_row = row; dirty(u); }
		}
		if (c && c->type == UI_CANVAS)
			ws_push(u->window, UI_EVENT_POINTER_MOVE, x - c->x, cy - c->y, buttons, (uint32_t)c->id);
	}
}

void ui_leave(int window) {
	uiwin_t* u = find(window);
	if (!u) return;
	if (u->kind == KIND_MENU) {
		if (u->menu_hover != -1) { u->menu_hover = -1; dirty(u); }
		return;
	}
	if (u->hover || u->caption_hover) {
		u->hover = 0;
		u->caption_hover = 0;
		dirty(u);
	}
}

void ui_wheel(int window, int x, int y, int delta) {
	uiwin_t* u = find(window);
	if (!u || u->kind == KIND_MENU) return;
	int cy = y - TITLE_H;
	control_t* c = control_at(u, x, cy);
	if (c && (c->type == UI_LIST || c->type == UI_TEXTAREA)) {
		scroll_by(c, delta * 3);
		dirty(u);
	} else {
		ws_push(u->window, RITOS_EVENT_MOUSE_WHEEL, x, cy, 0, (uint32_t)delta);
	}
}

static void move_focus(uiwin_t* u) {
	int start = -1;
	for (int i = 0; i < UI_MAX_CONTROLS; i++)
		if (u->controls[i].used && u->controls[i].id == u->focus) start = i;
	for (int k = 1; k <= UI_MAX_CONTROLS; k++) {
		control_t* c = &u->controls[(start + k + UI_MAX_CONTROLS) % UI_MAX_CONTROLS];
		if (c->used && focusable(c)) { u->focus = c->id; break; }
	}
	u->focus_visible = 1;
	dirty(u);
}

/* Keys for the focused control; returns 1 if it used the key */
static int control_key(uiwin_t* u, control_t* c, uint32_t key) {
	int ro = (c->style & UI_STYLE_READ_ONLY) != 0;
	switch (c->type) {
	case UI_BUTTON:
		if (key == '\n' || key == ' ') { click_control(u, c); return 1; }
		return 0;
	case UI_TOGGLE:
		if (key == ' ') { c->value = !c->value; notify(u, UI_EVENT_CHANGE, c); return 1; }
		return 0;
	case UI_LIST: {
		key &= ~(uint32_t)RITOS_KEY_SHIFT;
		int v = c->value, rows = list_rows(c);
		if (key == RITOS_KEY_UP) v--;
		else if (key == RITOS_KEY_DOWN) v++;
		else if (key == RITOS_KEY_HOME) v = 0;
		else if (key == RITOS_KEY_END) v = c->count - 1;
		else if (key == RITOS_KEY_PAGE_UP) v -= rows;
		else if (key == RITOS_KEY_PAGE_DOWN) v += rows;
		else if (key == '\n') { if (c->value >= 0) notify(u, UI_EVENT_SUBMIT, c); return 1; }
		else return 0;
		if (c->count == 0) return 1;
		if (v < 0) v = 0;
		if (v >= c->count) v = c->count - 1;
		if (v != c->value) { c->value = v; list_follow(c); notify(u, UI_EVENT_CHANGE, c); }
		return 1;
	}
	case UI_TEXTBOX:
	case UI_TEXTAREA: {
		int area = c->type == UI_TEXTAREA;
		int changed = 0;
		int shift = (key & RITOS_KEY_SHIFT) != 0;
		key &= ~(uint32_t)RITOS_KEY_SHIFT;
		int navigation = key == RITOS_KEY_LEFT || key == RITOS_KEY_RIGHT ||
		                 key == RITOS_KEY_HOME || key == RITOS_KEY_END ||
		                 key == RITOS_KEY_UP || key == RITOS_KEY_DOWN ||
		                 key == RITOS_KEY_PAGE_UP || key == RITOS_KEY_PAGE_DOWN;
		if (navigation) {
			if (ro && area && !shift && (key == RITOS_KEY_UP || key == RITOS_KEY_DOWN ||
			                             key == RITOS_KEY_PAGE_UP || key == RITOS_KEY_PAGE_DOWN)) {
				int step = (key == RITOS_KEY_UP || key == RITOS_KEY_DOWN) ? 1 : textarea_rows(c);
				scroll_by(c, (key == RITOS_KEY_UP || key == RITOS_KEY_PAGE_UP) ? -step : step);
				dirty(u);
				return 1;
			}
			if (!area && (key == RITOS_KEY_UP || key == RITOS_KEY_DOWN ||
			              key == RITOS_KEY_PAGE_UP || key == RITOS_KEY_PAGE_DOWN))
				return 0;
			/* Shift extends the selection; without it a selection collapses */
			if (shift) {
				if (c->sel < 0) c->sel = c->caret;
			} else if (has_selection(c) && (key == RITOS_KEY_LEFT || key == RITOS_KEY_RIGHT)) {
				int from, to;
				selection(c, &from, &to);
				c->caret = key == RITOS_KEY_LEFT ? from : to;
				c->sel = -1;
				key = 0;
			} else {
				c->sel = -1;
			}
		}
		if (navigation && key == 0) {
			/* collapsed above */
		} else if (key == RITOS_KEY_LEFT)  c->caret = prev_char(c, c->caret);
		else if (key == RITOS_KEY_RIGHT) c->caret = next_char(c, c->caret);
		else if (key == RITOS_KEY_HOME) {
			if (area) { while (c->caret > 0 && c->text[c->caret - 1] != '\n') c->caret--; }
			else c->caret = 0;
		} else if (key == RITOS_KEY_END) {
			if (area) c->caret = line_end(c, c->caret); else c->caret = c->len;
		} else if (key == RITOS_KEY_UP || key == RITOS_KEY_DOWN ||
		           key == RITOS_KEY_PAGE_UP || key == RITOS_KEY_PAGE_DOWN) {
			int font = (c->style & 0xF) ? font_for(c->style) : RITOS_FONT_BODY;
			int line = line_of(c, c->caret);
			int start = line_start(c, line);
			int px = slice_width(c->text, start, c->caret, font);
			int step = (key == RITOS_KEY_UP || key == RITOS_KEY_DOWN) ? 1 : textarea_rows(c);
			int target = (key == RITOS_KEY_UP || key == RITOS_KEY_PAGE_UP) ? line - step : line + step;
			int total = line_count(c);
			if (target < 0) target = 0;
			if (target >= total) target = total - 1;
			int ts = line_start(c, target), te = line_end(c, ts), at = ts;
			while (at < te && slice_width(c->text, ts, next_char(c, at), font) <= px) at = next_char(c, at);
			c->caret = at;
		} else if (key == RITOS_KEY_CTRL('a')) {
			c->sel = 0;
			c->caret = c->len;
		} else if (key == RITOS_KEY_CTRL('c')) {
			copy_selection(c);
			return 1;
		} else if (key == RITOS_KEY_CTRL('x')) {
			if (ro) { copy_selection(c); return 1; }
			copy_selection(c);
			changed = delete_selection(c);
		} else if (key == RITOS_KEY_CTRL('v')) {
			if (ro) return 1;
			delete_selection(c);
			if (g_clipboard_len) {
				if (area) {
					text_insert(c, g_clipboard, g_clipboard_len);
				} else {
					/* one line: line breaks become spaces */
					for (int i = 0; i < g_clipboard_len; i++) {
						char ch = g_clipboard[i];
						if (ch == '\r') continue;
						if (ch == '\n' || ch == '\t') ch = ' ';
						text_insert(c, &ch, 1);
					}
				}
			}
			changed = 1;
		} else if (ro) {
			return 0;
		} else if (key == '\b') {
			if (delete_selection(c)) changed = 1;
			else if (c->caret > 0) { text_erase(c, prev_char(c, c->caret), c->caret); changed = 1; }
		} else if (key == RITOS_KEY_DELETE) {
			if (delete_selection(c)) changed = 1;
			else if (c->caret < c->len) { text_erase(c, c->caret, next_char(c, c->caret)); changed = 1; }
		} else if (key == '\n') {
			if (!area) { notify(u, UI_EVENT_SUBMIT, c); return 1; }
			delete_selection(c);
			char nl = '\n';
			text_insert(c, &nl, 1); changed = 1;
		} else if (key == '\t' && area) {
			delete_selection(c);
			text_insert(c, "    ", 4); changed = 1;
		} else if (key >= 32 && key < 127) {
			delete_selection(c);
			char ch = (char)key;
			text_insert(c, &ch, 1); changed = 1;
		} else {
			return 0;
		}
		if (changed) c->sel = -1;
		g_caret_on = 1;
		if (area) textarea_follow_caret(c);
		if (changed) ws_push(u->window, UI_EVENT_CHANGE, c->id, c->len, 0, 0);
		dirty(u);
		return 1;
	}
	}
	return 0;
}

void ui_key(int window, uint32_t key) {
	uiwin_t* u = find(window);
	if (!u) return;
	if (u->kind == KIND_MENU) {
		int n = u->menu_count, i = u->menu_hover;
		if (key == RITOS_KEY_ESCAPE) { close_menu(u); return; }
		if (key == '\n' && i >= 0) { menu_choose(u, i); return; }
		if (key == RITOS_KEY_UP || key == RITOS_KEY_DOWN) {
			int step = key == RITOS_KEY_UP ? -1 : 1;
			for (int k = 0; k < n; k++) {
				i = (i + step + n) % n;
				if (i < 0) i = 0;
				if (!(u->menu[i].flags & (UI_MENU_SEPARATOR | UI_MENU_DISABLED))) break;
			}
			u->menu_hover = i;
			dirty(u);
		}
		return;
	}
	if (u->kind == KIND_DIALOG && key == RITOS_KEY_ESCAPE) { dialog_answer(u, -1); return; }
	control_t* c = control(u, u->focus);
	/* Tab moves the focus, except in a text area where it indents */
	if (key == '\t' && !(c && c->type == UI_TEXTAREA && !(c->style & UI_STYLE_READ_ONLY))) {
		move_focus(u);
		return;
	}
	if (c && c->enabled && control_key(u, c, key)) return;
	if (u->kind == KIND_APP) ws_push(u->window, RITOS_EVENT_KEY, 0, 0, 0, key);
}

void ui_focus_changed(int window, int focused) {
	uiwin_t* u = find(window);
	if (!u) return;
	u->focused = focused;
	g_caret_on = 1;
	dirty(u);
}

void ui_resized(int window) {
	uiwin_t* u = find(window);
	if (!u) return;
	layout(u);
	render(u);
	int cw, ch;
	client_size(u, &cw, &ch);
	if (u->kind == KIND_APP) ws_push(u->window, RITOS_EVENT_RESIZE, cw, ch, 0,
	                                 (ws_window_flags(window) & RITOS_WINDOW_MAXIMIZED) ? 1 : 0);
}

void ui_dismiss(int window) {
	uiwin_t* u = find(window);
	if (u && u->kind == KIND_MENU) close_menu(u);
}

/* Blink the text cursor of the focused text field */
static int caret_wanted(void) {
	uiwin_t* u = find(ws_focused_window());
	if (!u) return 0;
	control_t* c = control(u, u->focus);
	return c && (c->type == UI_TEXTBOX || c->type == UI_TEXTAREA) &&
	       !(c->style & UI_STYLE_READ_ONLY);
}

void ui_tick(void) {
	if (!caret_wanted()) return;
	uint32_t now = timer_milliseconds();
	if (now - g_caret_changed >= CARET_BLINK_MS) {
		g_caret_changed = now;
		g_caret_on = !g_caret_on;
		dirty(find(ws_focused_window()));
	}
}

uint32_t ui_next_tick_ms(uint32_t fallback) {
	for (int i = 0; i < UI_MAX_WINDOWS; i++)
		if (g_ui[i].used && (g_ui[i].dirty || g_ui[i].pending_show) && fallback > 16) fallback = 16;
	if (!caret_wanted()) return fallback;
	uint32_t since = timer_milliseconds() - g_caret_changed;
	uint32_t left = since >= CARET_BLINK_MS ? 1 : CARET_BLINK_MS - since;
	return left < fallback ? left : fallback;
}

/* ── Theme ────────────────────────────────────────────────────────────── */

int ui_get_theme(void) { return g_theme == &g_dark; }

void ui_set_theme(int dark) {
	const theme_t* t = dark ? &g_dark : &g_light;
	if (t == g_theme) return;
	g_theme = t;
	for (int i = 0; i < UI_MAX_WINDOWS; i++)
		if (g_ui[i].used) { g_ui[i].urgent = 1; dirty(&g_ui[i]); }
	/* Programs drawing their own content (canvases, the desktop) redraw */
	window_broadcast_settings_all();
}
