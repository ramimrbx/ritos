// SPDX-License-Identifier: GPL-2.0-only
#include <kernel/window_server.h>
#include <kernel/ui_toolkit.h>
#include <kernel/scheduler.h>
#include <kernel/interrupts.h>
#include <kernel/framebuffer.h>
#include <kernel/keyboard.h>
#include <kernel/mouse.h>
#include <kernel/physical_memory.h>
#include <kernel/virtual_memory.h>
#include <kernel/user_layout.h>
#include <kernel/debug_log.h>
#include <kernel/string.h>

/*
 * Window server and compositor (see window_server.h).
 *
 * All state here is touched only by kernel code, which is never
 * preempted: system calls from programs and the compositor thread take
 * turns, so no locking is needed. Input interrupt handlers only fill the
 * keyboard/mouse queues and wake the compositor.
 */

#define MAX_WINDOWS   48
#define EVENT_QUEUE   32
#define TASKBAR_PX    48          /* matches fluent::TASKBAR_H             */
#define SHADOW_MARGIN 40          /* damage around windows with a shadow   */
#define CORNER_RADIUS 8
#define DESKTOP_COLOR 0xFF0F1B2Du /* shown while no desktop is running     */
#define ANIM_MS       140         /* length of window animations           */
#define ANIM_MARGIN   72          /* damage around animating windows       */
#define RESIZE_EDGE   6           /* grab zone inside the window border    */
#define RESIZE_CORNER 16
#define MIN_WIDTH     320
#define MIN_HEIGHT    192

/* Window animations */
#define ANIM_NONE     0
#define ANIM_OPEN     1           /* fade in, slide up a little            */
#define ANIM_CLOSE    2           /* fade out (window already gone)        */
#define ANIM_HIDE     3           /* fade out, window stays                */
#define ANIM_MINIMIZE 4           /* fade out towards the taskbar          */
#define ANIM_RESTORE  5           /* back from the taskbar                 */

/* Resize edges */
#define EDGE_LEFT     1
#define EDGE_RIGHT    2
#define EDGE_BOTTOM   4

typedef struct {
	int       used;
	int       id;
	int       pid;
	int       layer;
	uint32_t  flags;
	int       x, y, w, h;
	uint32_t* pixels;           /* physical == kernel address           */
	uint32_t  frames;
	uint32_t  slot;             /* surface slot in the owner's space    */
	int       restore_x, restore_y, restore_w, restore_h;
	char      title[48];
	int       ghost;            /* closed, still fading out on screen   */
	int       anim;             /* ANIM_*                               */
	uint32_t  anim_start;
	ritos_event queue[EVENT_QUEUE];
	int       queue_head, queue_tail;
} window_t;

static window_t g_windows[MAX_WINDOWS];
static int      g_stack[MAX_WINDOWS];   /* indexes, bottom to top */
static int      g_stack_count = 0;
static int      g_next_id = 1;
static int      g_running = 0;

static int g_focus = 0;                 /* window ids, 0 = none */
static int g_hover = 0;
static int g_capture = 0;
static int g_drag = 0, g_drag_dx = 0, g_drag_dy = 0;

/* Resizing by an edge: the outline follows the pointer, the window
 * takes the new size when the button is released */
static int g_resize = 0, g_resize_edges = 0;
static int g_resize_px, g_resize_py;           /* pointer at the start  */
static int g_resize_x0, g_resize_y0, g_resize_w0, g_resize_h0;
static int g_preview_x, g_preview_y, g_preview_w, g_preview_h;

static int     g_pointer_x = 0, g_pointer_y = 0;
static uint8_t g_buttons = 0;

static int g_damaged = 0;
static int g_dx0, g_dy0, g_dx1, g_dy1;

/* ── Small helpers ────────────────────────────────────────────────────── */

static int screen_w(void) { return fb_screen_width(); }
static int screen_h(void) { return fb_screen_height(); }

static window_t* by_id(int id) {
	if (id <= 0) return 0;
	for (int i = 0; i < MAX_WINDOWS; i++)
		if (g_windows[i].used && g_windows[i].id == id) return &g_windows[i];
	return 0;
}

/* A window the calling program owns */
static window_t* owned(int id) {
	window_t* w = by_id(id);
	return (w && w->pid == scheduler_current_pid()) ? w : 0;
}

static int shown(const window_t* w) {
	return (w->flags & RITOS_WINDOW_VISIBLE) && !(w->flags & RITOS_WINDOW_MINIMIZED);
}

static int fading_out(const window_t* w) {
	return w->anim == ANIM_CLOSE || w->anim == ANIM_HIDE || w->anim == ANIM_MINIMIZE;
}

/* On screen right now: shown, or still playing its exit animation */
static int drawn(const window_t* w) {
	return shown(w) || (w->anim && fading_out(w));
}

static void copy_text(char* dst, const char* src, int max) {
	int i = 0;
	if (src) while (src[i] && i < max - 1) { dst[i] = src[i]; i++; }
	dst[i] = '\0';
}

static void wake_compositor(void) {
	scheduler_notify_input();
}

static void damage(int x, int y, int w, int h) {
	if (w <= 0 || h <= 0) return;
	int x1 = x + w, y1 = y + h;
	if (x < 0) x = 0;
	if (y < 0) y = 0;
	if (x1 > screen_w()) x1 = screen_w();
	if (y1 > screen_h()) y1 = screen_h();
	if (x >= x1 || y >= y1) return;
	if (!g_damaged) {
		g_dx0 = x; g_dy0 = y; g_dx1 = x1; g_dy1 = y1;
		g_damaged = 1;
	} else {
		if (x  < g_dx0) g_dx0 = x;
		if (y  < g_dy0) g_dy0 = y;
		if (x1 > g_dx1) g_dx1 = x1;
		if (y1 > g_dy1) g_dy1 = y1;
	}
	wake_compositor();
}

static void damage_window(const window_t* w) {
	int m = (w->flags & RITOS_WINDOW_SHADOW) ? SHADOW_MARGIN : 0;
	if (w->anim) m = ANIM_MARGIN;
	damage(w->x - m, w->y - m, w->w + 2 * m, w->h + 2 * m);
}

static void start_animation(window_t* w, int kind) {
	/* The desktop background and the taskbar never animate */
	if (w->layer != RITOS_LAYER_NORMAL && w->layer != RITOS_LAYER_POPUP) return;
	w->anim = kind;
	w->anim_start = timer_milliseconds();
	damage_window(w);
}

/* ── Events ───────────────────────────────────────────────────────────── */

static void push_event(window_t* w, uint32_t type, int x, int y,
                       uint32_t buttons, uint32_t key) {
	if (!w) return;
	/* Pointer movement merges into a waiting movement event */
	if (type == RITOS_EVENT_MOUSE_MOVE || type == RITOS_EVENT_WINDOWS_CHANGED ||
	    type == UI_EVENT_POINTER_MOVE) {
		if (w->queue_head != w->queue_tail) {
			int last = (w->queue_head + EVENT_QUEUE - 1) % EVENT_QUEUE;
			ritos_event* e = &w->queue[last];
			if (e->type == type && e->key == key) {
				e->x = x; e->y = y; e->buttons = buttons;
				e->time_ms = timer_milliseconds();
				return;
			}
		}
	}
	int next = (w->queue_head + 1) % EVENT_QUEUE;
	if (next == w->queue_tail) w->queue_tail = (w->queue_tail + 1) % EVENT_QUEUE;
	ritos_event* e = &w->queue[w->queue_head];
	e->type = type;
	e->window = w->id;
	e->x = x; e->y = y;
	e->buttons = buttons;
	e->key = key;
	e->time_ms = timer_milliseconds();
	w->queue_head = next;
	scheduler_signal_process(w->pid);
}

/* Tell the taskbar(s) the list of windows changed */
static void notify_panels(void) {
	for (int i = 0; i < MAX_WINDOWS; i++) {
		window_t* w = &g_windows[i];
		if (w->used && w->layer == RITOS_LAYER_PANEL)
			push_event(w, RITOS_EVENT_WINDOWS_CHANGED, 0, 0, 0, 0);
	}
}

/* ── Stacking and focus ───────────────────────────────────────────────── */

static int stack_position(const window_t* w) {
	int index = (int)(w - g_windows);
	for (int i = 0; i < g_stack_count; i++) if (g_stack[i] == index) return i;
	return -1;
}

static void stack_remove(window_t* w) {
	int pos = stack_position(w);
	if (pos < 0) return;
	for (int i = pos; i < g_stack_count - 1; i++) g_stack[i] = g_stack[i + 1];
	g_stack_count--;
}

/* Put a window on top of the other windows of its layer */
static void stack_raise(window_t* w) {
	stack_remove(w);
	int pos = g_stack_count;
	while (pos > 0 && g_windows[g_stack[pos - 1]].layer > w->layer) pos--;
	for (int i = g_stack_count; i > pos; i--) g_stack[i] = g_stack[i - 1];
	g_stack[pos] = (int)(w - g_windows);
	g_stack_count++;
}

static void set_focus(window_t* w) {
	int id = w ? w->id : 0;
	if (id == g_focus) return;
	window_t* old = by_id(g_focus);
	if (old) {
		old->flags &= ~RITOS_WINDOW_FOCUSED;
		if (old->flags & RITOS_WINDOW_UI) ui_focus_changed(old->id, 0);
		push_event(old, RITOS_EVENT_BLUR, 0, 0, 0, 0);
		damage_window(old);         /* shadow strength changes */
	}
	g_focus = id;
	if (w) {
		w->flags |= RITOS_WINDOW_FOCUSED;
		if (w->flags & RITOS_WINDOW_UI) ui_focus_changed(w->id, 1);
		push_event(w, RITOS_EVENT_FOCUS, 0, 0, 0, 0);
		damage_window(w);
	}
	notify_panels();
}

/* Give focus to the topmost application window that is on screen */
static void refocus(void) {
	for (int i = g_stack_count - 1; i >= 0; i--) {
		window_t* w = &g_windows[g_stack[i]];
		if (w->layer == RITOS_LAYER_NORMAL && shown(w)) { set_focus(w); return; }
	}
	set_focus(0);
}

static void activate(window_t* w) {
	if (w->flags & RITOS_WINDOW_MINIMIZED) start_animation(w, ANIM_RESTORE);
	else if (!(w->flags & RITOS_WINDOW_VISIBLE)) start_animation(w, ANIM_OPEN);
	w->flags |= RITOS_WINDOW_VISIBLE;
	w->flags &= ~RITOS_WINDOW_MINIMIZED;
	stack_raise(w);
	if (w->layer == RITOS_LAYER_NORMAL) set_focus(w);
	damage_window(w);
	notify_panels();
}

/* Topmost window under a screen point */
static window_t* hit_test(int x, int y) {
	for (int i = g_stack_count - 1; i >= 0; i--) {
		window_t* w = &g_windows[g_stack[i]];
		if (!shown(w) || (w->flags & RITOS_WINDOW_NO_INPUT)) continue;
		if (x >= w->x && x < w->x + w->w && y >= w->y && y < w->y + w->h) return w;
	}
	return 0;
}

/* ── Surfaces ─────────────────────────────────────────────────────────── */

/* Give a window a surface of the given size. Surfaces belong to the kernel:
 * programs never see them, they only send drawing requests. Whatever the
 * old surface showed is kept in the top-left corner, so a resized window
 * never flashes empty before it is painted again. */
static int surface_allocate(window_t* w, int width, int height) {
	uint32_t bytes  = (uint32_t)width * (uint32_t)height * 4u;
	uint32_t frames = (bytes + PAGE_SIZE - 1) / PAGE_SIZE;
	if (bytes > 0x01000000u) return 0;          /* 16 MiB: 2048x2048 */
	uint32_t phys = pmm_alloc_contiguous(frames);
	if (!phys) return 0;
	uint32_t* fresh = (uint32_t*)phys;
	memset(fresh, 0, frames * PAGE_SIZE);
	if (w->pixels) {
		int cw = w->w < width ? w->w : width;
		int ch = w->h < height ? w->h : height;
		for (int y = 0; y < ch; y++)
			memcpy(fresh + (size_t)y * width, w->pixels + (size_t)y * w->w, (size_t)cw * 4);
		pmm_free_contiguous((uint32_t)w->pixels, w->frames);
	}
	w->pixels = fresh;
	w->frames = frames;
	w->w = width;
	w->h = height;
	return 1;
}

static void forget(window_t* w) {
	if (w->pixels) pmm_free_contiguous((uint32_t)w->pixels, w->frames);
	stack_remove(w);
	memset(w, 0, sizeof(*w));
}

/* Forget a window. unmap: the owner is the running process and lives on.
 * A window on screen fades out first: it becomes a ghost that keeps its
 * pixels (owned by the kernel) until the animation ends. */
static void release(window_t* w, int unmap) {
	(void)unmap;
	damage_window(w);
	int id = w->id;
	if (w->flags & RITOS_WINDOW_UI) ui_window_gone(id);
	if (g_capture == id) g_capture = 0;
	if (g_hover == id)   g_hover = 0;
	if (g_drag == id)    g_drag = 0;
	if (g_resize == id)  g_resize = 0;

	int animate = drawn(w) && w->pixels &&
	              (w->layer == RITOS_LAYER_NORMAL || w->layer == RITOS_LAYER_POPUP);
	if (animate) {
		w->id = 0;
		w->pid = 0;
		w->ghost = 1;
		w->flags &= ~(RITOS_WINDOW_VISIBLE | RITOS_WINDOW_FOCUSED);
		if (!fading_out(w) || w->anim == ANIM_HIDE) start_animation(w, ANIM_CLOSE);
		w->queue_head = w->queue_tail = 0;
	} else {
		forget(w);
	}
	if (g_focus == id) {
		g_focus = 0;
		refocus();
	}
}

/* ── Composition ──────────────────────────────────────────────────────── */

static int intersects(int x, int y, int w, int h) {
	return x < g_dx1 && y < g_dy1 && x + w > g_dx0 && y + h > g_dy0;
}

/* Where an animation stands: opacity 0..255 and a vertical offset.
 * Returns 0 once it is over. */
static int animation_state(window_t* w, int* opacity, int* offset) {
	*opacity = 255; *offset = 0;
	if (!w->anim) return 0;
	uint32_t t = timer_milliseconds() - w->anim_start;
	if (t >= ANIM_MS) return 0;
	int p = (int)(t * 256 / ANIM_MS);                 /* 0..255 linear   */
	int ease = 256 - ((256 - p) * (256 - p) >> 8);    /* ease out        */
	int rise = 256 - ease;                            /* 256 -> 0        */
	int slide = w->layer == RITOS_LAYER_POPUP ? 12 : 10;
	switch (w->anim) {
	case ANIM_OPEN:     *opacity = ease;       *offset = slide * rise >> 8; break;
	case ANIM_CLOSE:
	case ANIM_HIDE:     *opacity = rise;       *offset = slide * ease >> 8; break;
	case ANIM_MINIMIZE: *opacity = rise;       *offset = 80 * ease >> 8;    break;
	case ANIM_RESTORE:  *opacity = ease;       *offset = 80 * rise >> 8;    break;
	}
	if (*opacity > 255) *opacity = 255;
	return 1;
}

static int animations_running(void) {
	for (int i = 0; i < MAX_WINDOWS; i++)
		if (g_windows[i].used && g_windows[i].anim) return 1;
	return 0;
}

/* Advance animations: damage what moves, retire what has finished */
static void step_animations(void) {
	for (int i = 0; i < MAX_WINDOWS; i++) {
		window_t* w = &g_windows[i];
		if (!w->used || !w->anim) continue;
		damage_window(w);
		int opacity, offset;
		if (!animation_state(w, &opacity, &offset)) {
			w->anim = ANIM_NONE;
			if (w->ghost) forget(w);
		}
	}
}

static void compose(void) {
	if (!g_damaged) return;
	g_damaged = 0;
	fb_set_clip(g_dx0, g_dy0, g_dx1, g_dy1);

	int have_background = 0;
	for (int i = 0; i < g_stack_count; i++) {
		window_t* w = &g_windows[g_stack[i]];
		if (w->layer != RITOS_LAYER_BACKGROUND || !shown(w)) continue;
		fb_compose_surface(w->pixels, w->w, w->h, w->x, w->y,
		                   (w->flags & RITOS_WINDOW_OPAQUE) != 0, 255);
		have_background = 1;
	}
	if (!have_background)
		fb_fill_rect(g_dx0, g_dy0, g_dx1 - g_dx0, g_dy1 - g_dy0, DESKTOP_COLOR);

	for (int i = 0; i < g_stack_count; i++) {
		window_t* w = &g_windows[g_stack[i]];
		if (w->layer == RITOS_LAYER_BACKGROUND || !drawn(w)) continue;
		int opacity, offset;
		animation_state(w, &opacity, &offset);
		int y = w->y + offset;
		int shadow = (w->flags & RITOS_WINDOW_SHADOW) && !(w->flags & RITOS_WINDOW_MAXIMIZED);
		if (shadow && intersects(w->x - SHADOW_MARGIN, y - SHADOW_MARGIN,
		                         w->w + 2 * SHADOW_MARGIN, w->h + 2 * SHADOW_MARGIN)) {
			uint32_t strong = (uint32_t)(0x5C * opacity / 255) << 24;
			uint32_t soft   = (uint32_t)(0x38 * opacity / 255) << 24;
			if (w->id == g_focus || w->layer == RITOS_LAYER_POPUP)
				fb_shadow_rounded_rect(w->x, y + 6, w->w, w->h, CORNER_RADIUS, 28, strong);
			else
				fb_shadow_rounded_rect(w->x, y + 3, w->w, w->h, CORNER_RADIUS, 16, soft);
		}
		if (intersects(w->x, y, w->w, w->h))
			fb_compose_surface(w->pixels, w->w, w->h, w->x, y,
			                   (w->flags & RITOS_WINDOW_OPAQUE) != 0, opacity);
	}

	/* Outline of a window being resized */
	if (g_resize) {
		fb_fill_rounded_rect(g_preview_x, g_preview_y, g_preview_w, g_preview_h,
		                     CORNER_RADIUS, 0x220067C0u);
		fb_stroke_rounded_rect(g_preview_x, g_preview_y, g_preview_w, g_preview_h,
		                       CORNER_RADIUS, 0xE00067C0u);
		fb_stroke_rounded_rect(g_preview_x + 1, g_preview_y + 1, g_preview_w - 2,
		                       g_preview_h - 2, CORNER_RADIUS - 1, 0x800067C0u);
	}
	fb_clear_clip();
}

/* ── Input ────────────────────────────────────────────────────────────── */

static void clamp_move(window_t* w, int* x, int* y) {
	int sw = screen_w(), sh = screen_h();
	if (*x < 100 - w->w) *x = 100 - w->w;
	if (*x > sw - 100)   *x = sw - 100;
	if (*y < 0)          *y = 0;
	if (*y > sh - TASKBAR_PX - 32) *y = sh - TASKBAR_PX - 32;
}

/* Which edges of a window a point grabs (0 = none) */
static int resize_edges(const window_t* w, int x, int y) {
	if (!w || w->layer != RITOS_LAYER_NORMAL || !(w->flags & RITOS_WINDOW_RESIZABLE) ||
	    (w->flags & RITOS_WINDOW_MAXIMIZED) || !shown(w)) return 0;
	int left = w->x, right = w->x + w->w, top = w->y, bottom = w->y + w->h;
	if (x < left || x >= right || y < top || y >= bottom) return 0;
	int edges = 0;
	int below_title = y >= top + 32;          /* keep the caption buttons */
	if (y >= bottom - RESIZE_EDGE) edges |= EDGE_BOTTOM;
	if (below_title && x < left + RESIZE_EDGE) edges |= EDGE_LEFT;
	if (below_title && x >= right - RESIZE_EDGE) edges |= EDGE_RIGHT;
	if (edges & EDGE_BOTTOM) {
		if (x < left + RESIZE_CORNER) edges |= EDGE_LEFT;
		if (x >= right - RESIZE_CORNER) edges |= EDGE_RIGHT;
	}
	if ((edges & (EDGE_LEFT | EDGE_RIGHT)) && y >= bottom - RESIZE_CORNER) edges |= EDGE_BOTTOM;
	return edges;
}

static void damage_preview(void) {
	damage(g_preview_x - 4, g_preview_y - 4, g_preview_w + 8, g_preview_h + 8);
}

static void update_resize(int x, int y) {
	int dx = x - g_resize_px, dy = y - g_resize_py;
	int nx = g_resize_x0, nw = g_resize_w0, nh = g_resize_h0;
	if (g_resize_edges & EDGE_RIGHT) nw = g_resize_w0 + dx;
	if (g_resize_edges & EDGE_LEFT)  nw = g_resize_w0 - dx;
	if (g_resize_edges & EDGE_BOTTOM) nh = g_resize_h0 + dy;
	/* Older apps are laid out in 8x16 character cells */
	window_t* rw = by_id(g_resize);
	if (!rw || !(rw->flags & RITOS_WINDOW_DECORATED)) {
		nw = (nw + 4) / 8 * 8;
		nh = (nh + 8) / 16 * 16;
	}
	if (nw < MIN_WIDTH) nw = MIN_WIDTH;
	if (nh < MIN_HEIGHT) nh = MIN_HEIGHT;
	if (nw > screen_w()) nw = screen_w() / 8 * 8;
	if (nh > screen_h() - TASKBAR_PX) nh = (screen_h() - TASKBAR_PX) / 16 * 16;
	if (g_resize_edges & EDGE_LEFT) nx = g_resize_x0 + g_resize_w0 - nw;
	if (nx == g_preview_x && nw == g_preview_w && nh == g_preview_h) return;
	damage_preview();
	g_preview_x = nx; g_preview_y = g_resize_y0; g_preview_w = nw; g_preview_h = nh;
	damage_preview();
}

static void finish_resize(void) {
	window_t* w = by_id(g_resize);
	damage_preview();
	g_resize = 0;
	if (!w) return;
	if (g_preview_w == w->w && g_preview_h == w->h && g_preview_x == w->x) return;
	damage_window(w);
	if (!surface_allocate(w, g_preview_w, g_preview_h)) return;
	w->x = g_preview_x;
	if (w->flags & RITOS_WINDOW_UI) ui_resized(w->id);
	else push_event(w, RITOS_EVENT_RESIZE, w->w, w->h, 0, 0);
	damage_window(w);
}

/* ── Pointer shapes ───────────────────────────────────────────────────── */

#define CURSOR_ARROW    0
#define CURSOR_SIZE_WE  1   /* left-right    */
#define CURSOR_SIZE_NS  2   /* up-down       */
#define CURSOR_SIZE_NWSE 3  /* diagonal \    */
#define CURSOR_SIZE_NESW 4  /* diagonal /    */

static int g_cursor_shape = -1;
static int g_hot_x = 0, g_hot_y = 0;

static const char* const g_arrow[20] = {
	"X...........", "XX..........", "X#X.........", "X##X........",
	"X###X.......", "X####X......", "X#####X.....", "X######X....",
	"X#######X...", "X########X..", "X#########X.", "X######XXXXX",
	"X###X##X....", "X##X.X##X...", "X#X..X##X...", "XX....X##X..",
	"......X##X..", ".......X##X.", ".......X##X.", "........XX..",
};

/* Resize pointers: X = black outline, # = white, . = clear */
static const char* const g_cursor_we[11] = {
	"....XXX.......XXX....",
	"...XX#X.......X#XX...",
	"..XX##X.......X##XX..",
	".XX###X.......X###XX.",
	"XX####XXXXXXXXX####XX",
	"X###################X",
	"XX####XXXXXXXXX####XX",
	".XX###X.......X###XX.",
	"..XX##X.......X##XX..",
	"...XX#X.......X#XX...",
	"....XXX.......XXX....",
};
static const char* const g_cursor_ns[21] = {
	"....XXX....",
	"...XX#XX...",
	"..XX###XX..",
	".XX#####XX.",
	"XX#######XX",
	"X#########X",
	"XXXXX#XXXXX",
	"....X#X....",
	"....X#X....",
	"....X#X....",
	"....X#X....",
	"....X#X....",
	"....X#X....",
	"....X#X....",
	"XXXXX#XXXXX",
	"X#########X",
	"XX#######XX",
	".XX#####XX.",
	"..XX###XX..",
	"...XX#XX...",
	"....XXX....",
};
static const char* const g_cursor_nwse[17] = {
	"XXXXXXXX.........",
	"X######X.........",
	"X#####XX.........",
	"X####XX..........",
	"X#####XX.........",
	"X##XX##XX........",
	"X#XXXX##XX.......",
	"XXX..XX##XX......",
	"......XX##XX.....",
	".......XX##XX.XXX",
	"........XX##XXX#X",
	".........XX##X##X",
	"..........XX####X",
	"..........XX####X",
	".........XX#####X",
	".........X######X",
	".........XXXXXXXX",
};
static const char* const g_cursor_nesw[17] = {
	".........XXXXXXXX",
	".........X######X",
	".........XX#####X",
	"..........XX####X",
	".........XX#####X",
	"........XX##XX##X",
	".......XX##XXXX#X",
	"......XX##XX..XXX",
	".....XX##XX......",
	"XXX.XX##XX.......",
	"X#XXX##XX........",
	"X##X##XX.........",
	"X####XX..........",
	"X####XX..........",
	"X#####XX.........",
	"X######X.........",
	"XXXXXXXX.........",
};

static void load_cursor(const char* const* rows, int w, int h, int hot_x, int hot_y) {
	static uint32_t image[32 * 32];
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			char c = rows[y][x];
			image[y * w + x] = c == 'X' ? 0xFF000000u : c == '#' ? 0xFFFFFFFFu : 0;
		}
	fb_set_cursor_image(image, w, h);
	g_hot_x = hot_x; g_hot_y = hot_y;
}

static void set_cursor_shape(int shape) {
	if (shape == g_cursor_shape) return;
	g_cursor_shape = shape;
	switch (shape) {
	case CURSOR_SIZE_WE:   load_cursor(g_cursor_we, 21, 11, 10, 5); break;
	case CURSOR_SIZE_NS:   load_cursor(g_cursor_ns, 11, 21, 5, 10); break;
	case CURSOR_SIZE_NWSE: load_cursor(g_cursor_nwse, 17, 17, 8, 8); break;
	case CURSOR_SIZE_NESW: load_cursor(g_cursor_nesw, 17, 17, 8, 8); break;
	default:               load_cursor(g_arrow, 12, 20, 0, 0); break;
	}
}

static int shape_for_edges(int edges) {
	if (!edges) return CURSOR_ARROW;
	if (edges == EDGE_LEFT || edges == EDGE_RIGHT) return CURSOR_SIZE_WE;
	if (edges == EDGE_BOTTOM) return CURSOR_SIZE_NS;
	if (edges == (EDGE_BOTTOM | EDGE_RIGHT)) return CURSOR_SIZE_NWSE;
	return CURSOR_SIZE_NESW;
}

static void pointer_event(int x, int y, uint8_t buttons) {
	uint8_t old = g_buttons;
	int moved = x != g_pointer_x || y != g_pointer_y;
	g_pointer_x = x; g_pointer_y = y; g_buttons = buttons;
	uint8_t pressed  = buttons & ~old;
	uint8_t released = old & ~buttons;

	/* A window being dragged by its title bar follows the pointer */
	if (g_drag) {
		window_t* w = by_id(g_drag);
		if (!w || !(buttons & 1)) {
			g_drag = 0;
		} else if (moved) {
			int nx = x - g_drag_dx, ny = y - g_drag_dy;
			clamp_move(w, &nx, &ny);
			if (nx != w->x || ny != w->y) {
				damage_window(w);
				w->x = nx; w->y = ny;
				damage_window(w);
			}
			return;
		}
		if (g_drag) return;
	}

	/* An edge being dragged: only the outline moves until release */
	if (g_resize) {
		if (!(buttons & 1)) finish_resize();
		else if (moved) update_resize(x, y);
		return;
	}

	window_t* hit = hit_test(x, y);
	int edges = g_capture ? 0 : resize_edges(hit, x, y);
	set_cursor_shape(shape_for_edges(edges));

	/* Pressing on an edge starts resizing instead of clicking the app */
	if ((pressed & 1) && edges) {
		if (stack_position(hit) != g_stack_count - 1 || g_focus != hit->id) {
			stack_raise(hit);
			set_focus(hit);
			damage_window(hit);
		}
		g_resize = hit->id;
		g_resize_edges = edges;
		g_resize_px = x; g_resize_py = y;
		g_resize_x0 = g_preview_x = hit->x;
		g_resize_y0 = g_preview_y = hit->y;
		g_resize_w0 = g_preview_w = hit->w;
		g_resize_h0 = g_preview_h = hit->h;
		damage_preview();
		return;
	}

	/* Hover tracking: tell a window when the pointer leaves it */
	int hover_id = hit ? hit->id : 0;
	if (!g_capture && hover_id != g_hover) {
		window_t* left = by_id(g_hover);
		if (left && (left->flags & RITOS_WINDOW_UI)) ui_leave(left->id);
		else if (left) push_event(left, RITOS_EVENT_MOUSE_LEAVE, 0, 0, buttons, 0);
		g_hover = hover_id;
	}

	if (pressed) {
		/* Clicking anywhere else closes open menus */
		for (int i = 0; i < MAX_WINDOWS; i++) {
			window_t* p = &g_windows[i];
			if (p->used && p->layer == RITOS_LAYER_POPUP && shown(p) && p != hit &&
			    !(p->flags & RITOS_WINDOW_NO_INPUT)) {
				if (p->flags & RITOS_WINDOW_UI) ui_dismiss(p->id);
				else push_event(p, RITOS_EVENT_DISMISS, 0, 0, 0, 0);
			}
		}
		if (hit) {
			if (hit->layer == RITOS_LAYER_NORMAL) {
				if (stack_position(hit) != g_stack_count - 1 || g_focus != hit->id) {
					stack_raise(hit);
					set_focus(hit);
					damage_window(hit);
				}
			} else if (hit->layer == RITOS_LAYER_BACKGROUND) {
				set_focus(0);
			}
			if (!g_capture) g_capture = hit->id;
		}
	}

	window_t* target = g_capture ? by_id(g_capture) : hit;
	if (target && (target->flags & RITOS_WINDOW_UI)) {
		/* Toolkit windows: the kernel handles the controls itself */
		ui_pointer(target->id, x - target->x, y - target->y, buttons, pressed,
		           released, moved);
	} else if (target) {
		int cx = x - target->x, cy = y - target->y;
		if (pressed)  push_event(target, RITOS_EVENT_MOUSE_DOWN, cx, cy, buttons, pressed);
		if (moved && !pressed && !released)
			push_event(target, RITOS_EVENT_MOUSE_MOVE, cx, cy, buttons, 0);
		if (released) push_event(target, RITOS_EVENT_MOUSE_UP, cx, cy, buttons, released);
	}
	if (released && buttons == 0) {
		int was = g_capture;
		g_capture = 0;
		/* Released outside the window that had the pointer captured */
		if (was && was != (hit ? hit->id : 0)) {
			window_t* w = by_id(was);
			if (w && (w->flags & RITOS_WINDOW_UI)) ui_leave(w->id);
			else if (w) push_event(w, RITOS_EVENT_MOUSE_LEAVE, 0, 0, 0, 0);
			g_hover = hit ? hit->id : 0;
		}
	}
}

static void wheel_event(int delta) {
	window_t* w = hit_test(g_pointer_x, g_pointer_y);
	if (!w) return;
	if (w->flags & RITOS_WINDOW_UI)
		ui_wheel(w->id, g_pointer_x - w->x, g_pointer_y - w->y, delta);
	else
		push_event(w, RITOS_EVENT_MOUSE_WHEEL, g_pointer_x - w->x, g_pointer_y - w->y,
		           g_buttons, (uint32_t)delta);
}

static window_t* top_popup(void) {
	for (int i = g_stack_count - 1; i >= 0; i--) {
		window_t* w = &g_windows[g_stack[i]];
		if (w->layer == RITOS_LAYER_POPUP && shown(w) &&
		    !(w->flags & RITOS_WINDOW_NO_INPUT)) return w;
	}
	return 0;
}

static void cycle_focus(void) {
	/* Bring the bottom-most application window to the front */
	for (int i = 0; i < g_stack_count; i++) {
		window_t* w = &g_windows[g_stack[i]];
		if (w->layer == RITOS_LAYER_NORMAL && shown(w)) {
			if (w->id == g_focus) continue;
			activate(w);
			return;
		}
	}
}

static void key_event(uint32_t key) {
	/* The Windows key belongs to the desktop: it opens the start menu */
	if (key == RITOS_KEY_SUPER) {
		for (int i = 0; i < MAX_WINDOWS; i++) {
			window_t* p = &g_windows[i];
			if (p->used && p->layer == RITOS_LAYER_PANEL) {
				push_event(p, RITOS_EVENT_KEY, 0, 0, 0, key);
				break;
			}
		}
		return;
	}
	window_t* popup = top_popup();
	if (popup) {
		if (popup->flags & RITOS_WINDOW_UI) ui_key(popup->id, key);
		else push_event(popup, RITOS_EVENT_KEY, 0, 0, 0, key);
		return;
	}
	window_t* w = by_id(g_focus);
	if (w && (w->flags & RITOS_WINDOW_UI)) { ui_key(w->id, key); return; }
	if (key == '\t') { cycle_focus(); return; }
	if (w) push_event(w, RITOS_EVENT_KEY, 0, 0, 0, key);
}

/* ── Compositor thread ────────────────────────────────────────────────── */

static void compositor_thread(void* unused) {
	(void)unused;
	set_cursor_shape(CURSOR_ARROW);
	g_pointer_x = screen_w() / 2;
	g_pointer_y = screen_h() / 2;
	damage(0, 0, screen_w(), screen_h());

	for (;;) {
		/* About 60 frames a second while something animates */
		uint32_t wait = animations_running() ? 15 : ui_next_tick_ms(250);
		scheduler_wait_input(wait);

		uint32_t key;
		while (keyboard_poll_key(&key)) key_event(key);
		MouseState m;
		while (mouse_poll(&m)) {
			pointer_event(m.pixel_x, m.pixel_y, m.buttons);
			if (m.wheel) wheel_event(m.wheel);
		}

		ui_tick();
		ui_render_pending();
		step_animations();
		compose();
		fb_set_cursor_pos(g_pointer_x - g_hot_x, g_pointer_y - g_hot_y);
		fb_flush();
	}
}

void window_server_start(void) {
	if (g_running || !fb_is_available()) return;
	memset(g_windows, 0, sizeof(g_windows));
	g_stack_count = 0;
	g_running = 1;
	thread_create_kernel("compositor", compositor_thread, 0);
}

int window_server_running(void) { return g_running; }

/* ── Program interface ────────────────────────────────────────────────── */

int window_create(const ritos_window_spec* spec) {
	return ws_create(scheduler_current_pid(), spec, 0);
}

int ws_create(int pid, const ritos_window_spec* spec, uint32_t internal_flags) {
	if (!g_running || !pid || !spec) return -1;
	ritos_window_spec s = *spec;
	if (s.layer < RITOS_LAYER_BACKGROUND || s.layer > RITOS_LAYER_POPUP) return -1;
	if (s.width <= 0 || s.height <= 0 || s.width > screen_w() || s.height > screen_h()) return -1;

	window_t* w = 0;
	for (int i = 0; i < MAX_WINDOWS; i++) if (!g_windows[i].used) { w = &g_windows[i]; break; }
	if (!w) return -1;

	memset(w, 0, sizeof(*w));
	w->pid   = pid;
	w->layer = s.layer;
	w->flags = s.flags & (RITOS_WINDOW_VISIBLE | RITOS_WINDOW_SHADOW | RITOS_WINDOW_OPAQUE |
	                      RITOS_WINDOW_RESIZABLE | RITOS_WINDOW_NO_INPUT);
	w->flags |= internal_flags;
	w->x = s.x; w->y = s.y;
	copy_text(w->title, s.title, sizeof(w->title));
	if (!surface_allocate(w, s.width, s.height)) {
		memset(w, 0, sizeof(*w));
		return -1;
	}
	w->id = g_next_id++;
	w->used = 1;
	stack_raise(w);
	if (w->layer == RITOS_LAYER_NORMAL && shown(w)) set_focus(w);
	if (shown(w)) start_animation(w, ANIM_OPEN);
	damage_window(w);
	notify_panels();
	return w->id;
}

void window_destroy(int id) {
	window_t* w = owned(id);
	if (!w) return;
	release(w, 1);
	notify_panels();
}

int window_info(int id, ritos_window_info* out) {
	window_t* w = by_id(id);
	if (!w || !out) return 0;
	out->x = w->x; out->y = w->y;
	out->width = w->w; out->height = w->h;
	out->flags = w->flags;
	out->pixels = 0;            /* surfaces are kernel memory */
	return 1;
}

int window_begin_paint(int id, int origin_x, int origin_y) {
	if (id == 0) { process_set_paint_target(0, 0, 0); return 1; }
	window_t* w = owned(id);
	/* Toolkit windows are painted by the system; programs draw into
	 * their canvas controls instead */
	if (!w || (w->flags & RITOS_WINDOW_UI)) return 0;
	process_set_paint_target(id, origin_x, origin_y);
	return 1;
}

int window_paint_target(uint32_t** pixels, int* width, int* height,
                        int* origin_x, int* origin_y) {
	int ox = 0, oy = 0;
	int id = process_get_paint_target(&ox, &oy);
	int canvas = process_get_paint_control();
	if (canvas) {
		*origin_x = *origin_y = 0;
		return ui_canvas_target(id, canvas, pixels, width, height);
	}
	window_t* w = owned(id);
	if (!w || !w->pixels) return 0;
	*pixels = w->pixels;
	*width = w->w; *height = w->h;
	*origin_x = ox; *origin_y = oy;
	return 1;
}

void window_present(int id, int x, int y, int w_, int h_) {
	window_t* w = owned(id);
	if (!w) return;
	if (w_ <= 0 || h_ <= 0) { x = 0; y = 0; w_ = w->w; h_ = w->h; }
	if (x < 0) { w_ += x; x = 0; }
	if (y < 0) { h_ += y; y = 0; }
	if (x + w_ > w->w) w_ = w->w - x;
	if (y + h_ > w->h) h_ = w->h - y;
	if (shown(w)) damage(w->x + x, w->y + y, w_, h_);
}

static int maximize(window_t* w) {
	if (w->flags & RITOS_WINDOW_MAXIMIZED) return 1;
	/* Same rule as ritos::Window::set_maximized: whole cells, rounded up;
	 * toolkit windows simply take the work area */
	int nw = ((screen_w() + 7) / 8) * 8;
	int nh = ((screen_h() - TASKBAR_PX + 15) / 16) * 16;
	if (nw > screen_w()) nw -= 8;          /* surfaces never exceed the screen */
	if (w->flags & RITOS_WINDOW_DECORATED) {
		nw = screen_w();
		nh = screen_h() - TASKBAR_PX;
	}
	damage_window(w);
	int ox = w->x, oy = w->y, ow = w->w, oh = w->h;
	if (!surface_allocate(w, nw, nh)) return 0;
	w->restore_x = ox; w->restore_y = oy; w->restore_w = ow; w->restore_h = oh;
	w->x = 0; w->y = 0;
	w->flags |= RITOS_WINDOW_MAXIMIZED;
	if (w->flags & RITOS_WINDOW_UI) ui_resized(w->id);
	else push_event(w, RITOS_EVENT_RESIZE, nw, nh, 0, 1);
	damage_window(w);
	return 1;
}

static int restore(window_t* w) {
	if (!(w->flags & RITOS_WINDOW_MAXIMIZED)) return 1;
	damage_window(w);
	if (!surface_allocate(w, w->restore_w, w->restore_h)) return 0;
	w->x = w->restore_x; w->y = w->restore_y;
	w->flags &= ~RITOS_WINDOW_MAXIMIZED;
	if (w->flags & RITOS_WINDOW_UI) ui_resized(w->id);
	else push_event(w, RITOS_EVENT_RESIZE, w->w, w->h, 0, 0);
	damage_window(w);
	return 1;
}

int window_set_state(int id, int action) {
	window_t* w = by_id(id);
	if (!w) return 0;
	int mine = w->pid == scheduler_current_pid();

	switch (action) {
	case RITOS_WINDOW_SHOW:
		if (!mine) return 0;
		if (!shown(w)) start_animation(w, ANIM_OPEN);
		w->flags |= RITOS_WINDOW_VISIBLE;
		stack_raise(w);
		if (w->layer == RITOS_LAYER_NORMAL) set_focus(w);
		damage_window(w);
		notify_panels();
		return 1;
	case RITOS_WINDOW_HIDE:
		if (!mine) return 0;
		if (shown(w)) start_animation(w, ANIM_HIDE);
		w->flags &= ~RITOS_WINDOW_VISIBLE;
		damage_window(w);
		if (g_focus == w->id) refocus();
		notify_panels();
		return 1;
	case RITOS_WINDOW_MINIMIZE:
		if (w->layer != RITOS_LAYER_NORMAL) return 0;
		if (shown(w)) start_animation(w, ANIM_MINIMIZE);
		w->flags |= RITOS_WINDOW_MINIMIZED;
		damage_window(w);
		if (g_focus == w->id) refocus();
		notify_panels();
		return 1;
	case RITOS_WINDOW_ACTIVATE:
		activate(w);
		return 1;
	case RITOS_WINDOW_TOGGLE:
		if (shown(w) && g_focus == w->id) return window_set_state(id, RITOS_WINDOW_MINIMIZE);
		activate(w);
		return 1;
	case RITOS_WINDOW_MAXIMIZE:
		if (!mine) return 0;
		return maximize(w);
	case RITOS_WINDOW_RESTORE:
		if (!mine) return 0;
		return restore(w);
	case RITOS_WINDOW_BEGIN_MOVE:
		if (!mine || (w->flags & RITOS_WINDOW_MAXIMIZED) || !(g_buttons & 1)) return 0;
		g_drag = w->id;
		g_drag_dx = g_pointer_x - w->x;
		g_drag_dy = g_pointer_y - w->y;
		return 1;
	case RITOS_WINDOW_CLOSE:
		push_event(w, RITOS_EVENT_CLOSE, 0, 0, 0, 0);
		return 1;
	}
	return 0;
}

void window_set_title(int id, const char* title) {
	window_t* w = owned(id);
	if (!w) return;
	copy_text(w->title, title, sizeof(w->title));
	notify_panels();
}

int window_move(int id, int x, int y) {
	window_t* w = owned(id);
	if (!w) return 0;
	damage_window(w);
	w->x = x; w->y = y;
	damage_window(w);
	return 1;
}

int window_list(ritos_window_entry* out, int max) {
	int n = 0;
	/* Oldest first: ids grow with creation */
	int last = 0;
	while (n < max) {
		window_t* next = 0;
		for (int i = 0; i < MAX_WINDOWS; i++) {
			window_t* w = &g_windows[i];
			if (w->used && w->id > last && (!next || w->id < next->id)) next = w;
		}
		if (!next) break;
		last = next->id;
		ritos_window_entry* e = &out[n++];
		e->id = next->id;
		e->pid = next->pid;
		e->layer = next->layer;
		e->flags = next->flags;
		copy_text(e->title, next->title, sizeof(e->title));
		process_program_path(next->pid, e->program, sizeof(e->program));
	}
	return n;
}

static int take_event(int pid, ritos_event* out) {
	window_t* best = 0;
	for (int i = 0; i < MAX_WINDOWS; i++) {
		window_t* w = &g_windows[i];
		if (!w->used || w->pid != pid || w->queue_head == w->queue_tail) continue;
		if (!best || w->queue[w->queue_tail].time_ms < best->queue[best->queue_tail].time_ms)
			best = w;
	}
	if (!best) return 0;
	*out = best->queue[best->queue_tail];
	best->queue_tail = (best->queue_tail + 1) % EVENT_QUEUE;
	return 1;
}

int window_wait_event(ritos_event* out, uint32_t timeout_ms) {
	int pid = scheduler_current_pid();
	if (!pid || !out) return 0;
	uint32_t deadline = timer_milliseconds() + timeout_ms;
	ui_program_idle(pid);
	for (;;) {
		if (take_event(pid, out)) return 1;
		uint32_t wait = 0;
		if (timeout_ms) {
			int32_t left = (int32_t)(deadline - timer_milliseconds());
			if (left <= 0) return 0;
			wait = (uint32_t)left;
		}
		scheduler_wait_event(wait);
	}
}

int window_activate_program(int pid) {
	window_t* best = 0;
	for (int i = g_stack_count - 1; i >= 0; i--) {
		window_t* w = &g_windows[g_stack[i]];
		if (w->pid == pid && w->layer == RITOS_LAYER_NORMAL) { best = w; break; }
	}
	if (!best) return 0;
	activate(best);
	return 1;
}

void window_server_process_exited(int pid) {
	int changed = 0;
	for (int i = 0; i < MAX_WINDOWS; i++) {
		if (g_windows[i].used && g_windows[i].pid == pid) {
			release(&g_windows[i], 0);
			changed = 1;
		}
	}
	if (changed) notify_panels();
}

/* ── For the UI toolkit (kernel only) ─────────────────────────────────── */

int ws_surface(int id, uint32_t** pixels, int* width, int* height) {
	window_t* w = by_id(id);
	if (!w || !w->pixels) return 0;
	*pixels = w->pixels; *width = w->w; *height = w->h;
	return 1;
}

void ws_present(int id, int x, int y, int w_, int h_) {
	window_t* w = by_id(id);
	if (!w) return;
	if (w_ <= 0 || h_ <= 0) { x = 0; y = 0; w_ = w->w; h_ = w->h; }
	if (shown(w)) damage(w->x + x, w->y + y, w_, h_);
}

void ws_push(int id, uint32_t type, int x, int y, uint32_t buttons, uint32_t key) {
	push_event(by_id(id), type, x, y, buttons, key);
}

int ws_window_pid(int id) {
	window_t* w = by_id(id);
	return w ? w->pid : 0;
}

uint32_t ws_window_flags(int id) {
	window_t* w = by_id(id);
	return w ? w->flags : 0;
}

void ws_window_rect(int id, int* x, int* y, int* w_, int* h_) {
	window_t* w = by_id(id);
	if (!w) { *x = *y = *w_ = *h_ = 0; return; }
	*x = w->x; *y = w->y; *w_ = w->w; *h_ = w->h;
}

void ws_begin_move(int id) {
	window_t* w = by_id(id);
	if (!w || (w->flags & RITOS_WINDOW_MAXIMIZED) || !(g_buttons & 1)) return;
	g_drag = w->id;
	g_drag_dx = g_pointer_x - w->x;
	g_drag_dy = g_pointer_y - w->y;
	g_capture = 0;
}

void ws_action(int id, int action) {
	window_t* w = by_id(id);
	if (!w) return;
	switch (action) {
	case RITOS_WINDOW_MINIMIZE:
		if (shown(w)) start_animation(w, ANIM_MINIMIZE);
		w->flags |= RITOS_WINDOW_MINIMIZED;
		damage_window(w);
		if (g_focus == w->id) refocus();
		notify_panels();
		break;
	case RITOS_WINDOW_MAXIMIZE: maximize(w); notify_panels(); break;
	case RITOS_WINDOW_RESTORE:  restore(w);  notify_panels(); break;
	case RITOS_WINDOW_ACTIVATE: activate(w); break;
	case RITOS_WINDOW_SHOW:
		if (!shown(w)) start_animation(w, ANIM_OPEN);
		w->flags |= RITOS_WINDOW_VISIBLE;
		stack_raise(w);
		if (w->layer == RITOS_LAYER_NORMAL) set_focus(w);
		damage_window(w);
		notify_panels();
		break;
	case RITOS_WINDOW_HIDE:
		if (shown(w)) start_animation(w, ANIM_HIDE);
		w->flags &= ~RITOS_WINDOW_VISIBLE;
		damage_window(w);
		if (g_focus == w->id) refocus();
		notify_panels();
		break;
	}
}

void ws_destroy(int id) {
	window_t* w = by_id(id);
	if (!w) return;
	release(w, 0);
	notify_panels();
}

void ws_move(int id, int x, int y) {
	window_t* w = by_id(id);
	if (!w) return;
	damage_window(w);
	w->x = x; w->y = y;
	damage_window(w);
}

void ws_pointer(int* x, int* y, uint8_t* buttons) {
	*x = g_pointer_x; *y = g_pointer_y;
	if (buttons) *buttons = g_buttons;
}

int ws_focused_window(void) { return g_focus; }

/* Kill a program that stopped answering (second click on its close button) */
void ws_title_changed(int id) { (void)id; notify_panels(); }

/* Tell the desktop and the panels that a system setting changed */
void window_broadcast_settings(void) {
	for (int i = 0; i < MAX_WINDOWS; i++) {
		window_t* w = &g_windows[i];
		if (w->used && (w->layer == RITOS_LAYER_PANEL || w->layer == RITOS_LAYER_BACKGROUND))
			push_event(w, RITOS_EVENT_SETTINGS_CHANGED, 0, 0, 0, 0);
	}
}

/* Every window: a system setting such as the theme or the screen changed */
void window_broadcast_settings_all(void) {
	for (int i = 0; i < MAX_WINDOWS; i++) {
		window_t* w = &g_windows[i];
		if (w->used && !w->ghost) push_event(w, RITOS_EVENT_SETTINGS_CHANGED, 0, 0, 0, 0);
	}
}

/* The screen changed size (display mode or scale): fit every window to it
 * and draw everything again */
void window_server_screen_changed(void) {
	int sw = screen_w(), sh = screen_h();
	for (int i = 0; i < MAX_WINDOWS; i++) {
		window_t* w = &g_windows[i];
		if (!w->used) continue;
		if (w->ghost) { w->anim = ANIM_NONE; forget(w); continue; }
		w->anim = ANIM_NONE;
		if (w->layer == RITOS_LAYER_BACKGROUND || w->layer == RITOS_LAYER_PANEL) continue;
		if (w->flags & RITOS_WINDOW_MAXIMIZED) {
			int rx = w->restore_x, ry = w->restore_y, rw = w->restore_w, rh = w->restore_h;
			w->flags &= ~RITOS_WINDOW_MAXIMIZED;
			maximize(w);
			w->restore_x = rx; w->restore_y = ry; w->restore_w = rw; w->restore_h = rh;
			if (w->restore_w > sw) w->restore_w = sw;
			if (w->restore_h > sh - TASKBAR_PX) w->restore_h = sh - TASKBAR_PX;
			continue;
		}
		/* Too big for the new screen: a resizable window shrinks */
		int nw = w->w, nh = w->h;
		if (nw > sw) nw = sw;
		if (nh > sh - TASKBAR_PX) nh = sh - TASKBAR_PX;
		if ((nw != w->w || nh != w->h) && (w->flags & RITOS_WINDOW_RESIZABLE) &&
		    surface_allocate(w, nw, nh)) {
			if (w->flags & RITOS_WINDOW_UI) ui_resized(w->id);
			else push_event(w, RITOS_EVENT_RESIZE, nw, nh, 0, 0);
		}
		if (w->x + w->w > sw) w->x = sw - w->w;
		if (w->y + w->h > sh - TASKBAR_PX) w->y = sh - TASKBAR_PX - w->h;
		if (w->x < 0) w->x = 0;
		if (w->y < 0) w->y = 0;
	}
	if (g_pointer_x >= sw) g_pointer_x = sw - 1;
	if (g_pointer_y >= sh) g_pointer_y = sh - 1;
	damage(0, 0, sw, sh);
	window_broadcast_settings_all();
}
