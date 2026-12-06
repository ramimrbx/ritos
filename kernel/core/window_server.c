#include <kernel/window_server.h>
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
	damage(w->x - m, w->y - m, w->w + 2 * m, w->h + 2 * m);
}

/* ── Events ───────────────────────────────────────────────────────────── */

static void push_event(window_t* w, uint32_t type, int x, int y,
                       uint32_t buttons, uint32_t key) {
	if (!w) return;
	/* Pointer movement merges into a waiting movement event */
	if (type == RITOS_EVENT_MOUSE_MOVE || type == RITOS_EVENT_WINDOWS_CHANGED) {
		if (w->queue_head != w->queue_tail) {
			int last = (w->queue_head + EVENT_QUEUE - 1) % EVENT_QUEUE;
			ritos_event* e = &w->queue[last];
			if (e->type == type) {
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
		push_event(old, RITOS_EVENT_BLUR, 0, 0, 0, 0);
		damage_window(old);         /* shadow strength changes */
	}
	g_focus = id;
	if (w) {
		w->flags |= RITOS_WINDOW_FOCUSED;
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
		if (!shown(w)) continue;
		if (x >= w->x && x < w->x + w->w && y >= w->y && y < w->y + w->h) return w;
	}
	return 0;
}

/* ── Surfaces ─────────────────────────────────────────────────────────── */

static uint32_t surface_address(const window_t* w) {
	return USER_SURFACE_BASE + w->slot * USER_SURFACE_SLOT;
}

static int free_slot(int pid) {
	for (uint32_t s = 0; s < USER_SURFACE_SLOTS; s++) {
		int taken = 0;
		for (int i = 0; i < MAX_WINDOWS; i++)
			if (g_windows[i].used && g_windows[i].pid == pid && g_windows[i].slot == s)
				taken = 1;
		if (!taken) return (int)s;
	}
	return -1;
}

/* Give a window a fresh (transparent) surface of the given size and map it
 * into its owner, which must be the running process. */
static int surface_allocate(window_t* w, int width, int height) {
	uint32_t bytes  = (uint32_t)width * (uint32_t)height * 4u;
	uint32_t frames = (bytes + PAGE_SIZE - 1) / PAGE_SIZE;
	if (bytes > USER_SURFACE_SLOT) return 0;
	uint32_t phys = pmm_alloc_contiguous(frames);
	if (!phys) return 0;
	memset((void*)phys, 0, frames * PAGE_SIZE);

	address_space_t* space = vm_active_space();
	if (w->pixels) vm_unmap_shared(space, surface_address(w), w->frames * PAGE_SIZE);
	if (!vm_map_shared(space, surface_address(w), phys, frames * PAGE_SIZE)) {
		vm_unmap_shared(space, surface_address(w), frames * PAGE_SIZE);
		pmm_free_contiguous(phys, frames);
		return 0;
	}
	if (w->pixels) pmm_free_contiguous((uint32_t)w->pixels, w->frames);
	w->pixels = (uint32_t*)phys;
	w->frames = frames;
	w->w = width;
	w->h = height;
	return 1;
}

/* Forget a window. unmap: the owner is the running process and lives on */
static void release(window_t* w, int unmap) {
	damage_window(w);
	if (w->pixels) {
		if (unmap) vm_unmap_shared(vm_active_space(), surface_address(w), w->frames * PAGE_SIZE);
		pmm_free_contiguous((uint32_t)w->pixels, w->frames);
	}
	stack_remove(w);
	int id = w->id;
	memset(w, 0, sizeof(*w));
	if (g_capture == id) g_capture = 0;
	if (g_hover == id)   g_hover = 0;
	if (g_drag == id)    g_drag = 0;
	if (g_focus == id) {
		g_focus = 0;
		refocus();
	}
}

/* ── Composition ──────────────────────────────────────────────────────── */

static int intersects(int x, int y, int w, int h) {
	return x < g_dx1 && y < g_dy1 && x + w > g_dx0 && y + h > g_dy0;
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
		                   (w->flags & RITOS_WINDOW_OPAQUE) != 0);
		have_background = 1;
	}
	if (!have_background)
		fb_fill_rect(g_dx0, g_dy0, g_dx1 - g_dx0, g_dy1 - g_dy0, DESKTOP_COLOR);

	for (int i = 0; i < g_stack_count; i++) {
		window_t* w = &g_windows[g_stack[i]];
		if (w->layer == RITOS_LAYER_BACKGROUND || !shown(w)) continue;
		int shadow = (w->flags & RITOS_WINDOW_SHADOW) && !(w->flags & RITOS_WINDOW_MAXIMIZED);
		if (shadow && intersects(w->x - SHADOW_MARGIN, w->y - SHADOW_MARGIN,
		                         w->w + 2 * SHADOW_MARGIN, w->h + 2 * SHADOW_MARGIN)) {
			if (w->id == g_focus)
				fb_shadow_rounded_rect(w->x, w->y + 6, w->w, w->h, CORNER_RADIUS, 28, 0x5C000000u);
			else
				fb_shadow_rounded_rect(w->x, w->y + 3, w->w, w->h, CORNER_RADIUS, 16, 0x38000000u);
		}
		if (intersects(w->x, w->y, w->w, w->h))
			fb_compose_surface(w->pixels, w->w, w->h, w->x, w->y,
			                   (w->flags & RITOS_WINDOW_OPAQUE) != 0);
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

	window_t* hit = hit_test(x, y);

	/* Hover tracking: tell a window when the pointer leaves it */
	int hover_id = hit ? hit->id : 0;
	if (!g_capture && hover_id != g_hover) {
		window_t* left = by_id(g_hover);
		if (left) push_event(left, RITOS_EVENT_MOUSE_LEAVE, 0, 0, buttons, 0);
		g_hover = hover_id;
	}

	if (pressed) {
		/* Clicking anywhere else closes open menus */
		for (int i = 0; i < MAX_WINDOWS; i++) {
			window_t* p = &g_windows[i];
			if (p->used && p->layer == RITOS_LAYER_POPUP && shown(p) && p != hit)
				push_event(p, RITOS_EVENT_DISMISS, 0, 0, 0, 0);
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
	if (target) {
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
			if (w) push_event(w, RITOS_EVENT_MOUSE_LEAVE, 0, 0, 0, 0);
			g_hover = hit ? hit->id : 0;
		}
	}
}

static window_t* top_popup(void) {
	for (int i = g_stack_count - 1; i >= 0; i--) {
		window_t* w = &g_windows[g_stack[i]];
		if (w->layer == RITOS_LAYER_POPUP && shown(w)) return w;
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

static void key_event(char c) {
	window_t* popup = top_popup();
	if (popup) {
		push_event(popup, RITOS_EVENT_KEY, 0, 0, 0, (uint8_t)c);
		return;
	}
	if (c == '\t') { cycle_focus(); return; }
	window_t* w = by_id(g_focus);
	if (w) push_event(w, RITOS_EVENT_KEY, 0, 0, 0, (uint8_t)c);
}

/* ── Pointer image (12x20 arrow, hotspot at the tip) ──────────────────── */

static const char* const g_arrow[20] = {
	"X...........", "XX..........", "X#X.........", "X##X........",
	"X###X.......", "X####X......", "X#####X.....", "X######X....",
	"X#######X...", "X########X..", "X#########X.", "X######XXXXX",
	"X###X##X....", "X##X.X##X...", "X#X..X##X...", "XX....X##X..",
	"......X##X..", ".......X##X.", ".......X##X.", "........XX..",
};

static void install_pointer(void) {
	static uint32_t image[12 * 20];
	for (int y = 0; y < 20; y++)
		for (int x = 0; x < 12; x++) {
			char c = g_arrow[y][x];
			image[y * 12 + x] = c == 'X' ? 0xFF000000u : c == '#' ? 0xFFFFFFFFu : 0;
		}
	fb_set_cursor_image(image, 12, 20);
}

/* ── Compositor thread ────────────────────────────────────────────────── */

static void compositor_thread(void* unused) {
	(void)unused;
	install_pointer();
	g_pointer_x = screen_w() / 2;
	g_pointer_y = screen_h() / 2;
	damage(0, 0, screen_w(), screen_h());

	for (;;) {
		scheduler_wait_input(250);

		char c;
		while (keyboard_poll(&c)) key_event(c);
		MouseState m;
		while (mouse_poll(&m)) pointer_event(m.pixel_x, m.pixel_y, m.buttons);

		compose();
		fb_set_cursor_pos(g_pointer_x, g_pointer_y);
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
	int pid = scheduler_current_pid();
	if (!g_running || !pid || !spec) return -1;
	ritos_window_spec s = *spec;
	if (s.layer < RITOS_LAYER_BACKGROUND || s.layer > RITOS_LAYER_POPUP) return -1;
	if (s.width <= 0 || s.height <= 0 || s.width > screen_w() || s.height > screen_h()) return -1;

	window_t* w = 0;
	for (int i = 0; i < MAX_WINDOWS; i++) if (!g_windows[i].used) { w = &g_windows[i]; break; }
	int slot = free_slot(pid);
	if (!w || slot < 0) return -1;

	memset(w, 0, sizeof(*w));
	w->pid   = pid;
	w->slot  = (uint32_t)slot;
	w->layer = s.layer;
	w->flags = s.flags & (RITOS_WINDOW_VISIBLE | RITOS_WINDOW_SHADOW | RITOS_WINDOW_OPAQUE);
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
	out->pixels = (w->pid == scheduler_current_pid())
	            ? (uint32_t*)surface_address(w) : 0;
	return 1;
}

int window_begin_paint(int id, int origin_x, int origin_y) {
	if (id == 0) { process_set_paint_target(0, 0, 0); return 1; }
	if (!owned(id)) return 0;
	process_set_paint_target(id, origin_x, origin_y);
	return 1;
}

int window_paint_target(uint32_t** pixels, int* width, int* height,
                        int* origin_x, int* origin_y) {
	int ox = 0, oy = 0;
	int id = process_get_paint_target(&ox, &oy);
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
	/* Same rule as ritos::Window::set_maximized: whole cells, rounded up */
	int nw = ((screen_w() + 7) / 8) * 8;
	int nh = ((screen_h() - TASKBAR_PX + 15) / 16) * 16;
	if (nw > screen_w()) nw -= 8;          /* surfaces never exceed the screen */
	damage_window(w);
	int ox = w->x, oy = w->y, ow = w->w, oh = w->h;
	if (!surface_allocate(w, nw, nh)) return 0;
	w->restore_x = ox; w->restore_y = oy; w->restore_w = ow; w->restore_h = oh;
	w->x = 0; w->y = 0;
	w->flags |= RITOS_WINDOW_MAXIMIZED;
	push_event(w, RITOS_EVENT_RESIZE, nw, nh, 0, 1);
	damage_window(w);
	return 1;
}

static int restore(window_t* w) {
	if (!(w->flags & RITOS_WINDOW_MAXIMIZED)) return 1;
	damage_window(w);
	if (!surface_allocate(w, w->restore_w, w->restore_h)) return 0;
	w->x = w->restore_x; w->y = w->restore_y;
	w->flags &= ~RITOS_WINDOW_MAXIMIZED;
	push_event(w, RITOS_EVENT_RESIZE, w->w, w->h, 0, 0);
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
		w->flags |= RITOS_WINDOW_VISIBLE;
		stack_raise(w);
		if (w->layer == RITOS_LAYER_NORMAL) set_focus(w);
		damage_window(w);
		notify_panels();
		return 1;
	case RITOS_WINDOW_HIDE:
		if (!mine) return 0;
		w->flags &= ~RITOS_WINDOW_VISIBLE;
		damage_window(w);
		if (g_focus == w->id) refocus();
		notify_panels();
		return 1;
	case RITOS_WINDOW_MINIMIZE:
		if (w->layer != RITOS_LAYER_NORMAL) return 0;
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
