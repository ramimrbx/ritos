#include <rit/ritos_api.h>
#include <rit/rbx_module.h>
#include <ritos/window.hpp>
#include <ritos/context_menu.hpp>
#include <stdint.h>
#include <stddef.h>

/*
 * Application host: turns an app module into a standalone program.
 *
 * Every app (.rbx in /system/executables) links this file. The kernel
 * starts the program at _start, which runs the app's rbx_module_init,
 * opens a window of the app's size, and then drives the app from window
 * events: clicks and keys go to the app, the title bar buttons and window
 * dragging are handled here, and every frame the app draws lands in its
 * own window surface. Each app is a separate process: if it crashes, only
 * its window goes away.
 */

extern const RitOS_API* g_api;
extern "C" rbx_module* rbx_module_init(const RitOS_API* api, const Desktop_Interface* desktop);
extern "C" void* memset(void* buffer, int value, size_t size);

static rbx_module*       g_module = nullptr;
static int               g_window = -1;
static ritos_window_info g_info;
static char              g_title[48];

/* Pointer inside the window (window coordinates), -1 when outside */
static int g_pointer_x = -1, g_pointer_y = -1;

/* Double click on the title bar */
static uint32_t g_last_title_click = 0;

/* Apps that show live information get redrawn every second */
static bool g_live = false;

/* Right click on the title bar: the window menu */
static ritos::ContextMenu g_menu;
enum { MENU_RESTORE = 1, MENU_MINIMIZE, MENU_MAXIMIZE, MENU_CLOSE };

/* ── The desktop interface an app sees ────────────────────────────────── */

static int  host_zero()                 { return 0; }
static const char* host_no_title(int)   { return ""; }
static int  host_no_flag(int)           { return 0; }
static void host_no_toggle(int)         {}
static void host_launch(const char* t)  { if (g_api->version >= 3) g_api->spawn(t); }
static int  host_mouse_px_x()           { return g_pointer_x; }
static int  host_mouse_px_y()           { return g_pointer_y; }
static int  host_mouse_x()              { return g_pointer_x < 0 ? -1 : g_pointer_x / 8; }
static int  host_mouse_y()              { return g_pointer_y < 0 ? -1 : g_pointer_y / 16; }
static void host_set_menu(int)          {}
static const unsigned int* host_no_icon(int) { return nullptr; }

static const Desktop_Interface g_host_interface = {
	.get_window_count    = host_zero,
	.get_window_title    = host_no_title,
	.is_window_active    = host_no_flag,
	.is_window_visible   = host_no_flag,
	.is_window_minimized = host_no_flag,
	.toggle_window       = host_no_toggle,
	.launch_app          = host_launch,
	.get_mouse_x         = host_mouse_x,
	.get_mouse_y         = host_mouse_y,
	.is_start_menu_open  = host_zero,
	.set_start_menu_open = host_set_menu,
	.get_mouse_px_x      = host_mouse_px_x,
	.get_mouse_px_y      = host_mouse_px_y,
	.get_window_icon     = host_no_icon,
};

/* ── Helpers ──────────────────────────────────────────────────────────── */

static bool same_text(const char* a, const char* b) {
	int i = 0;
	while (a[i] && a[i] == b[i]) i++;
	return a[i] == b[i];
}

static void copy_text(char* dst, const char* src, int max) {
	int i = 0;
	while (src && src[i] && i < max - 1) { dst[i] = src[i]; i++; }
	dst[i] = '\0';
}

static bool in_caption_row(int y) { return y >= 0 && y < ritos::kTitlebarPx; }

static void redraw() {
	if (!g_api->window_info(g_window, &g_info) || !g_info.pixels) return;
	g_api->window_begin_paint(g_window, 0, 0);
	/* Start from transparent so the rounded corners stay see-through */
	memset(g_info.pixels, 0, (size_t)g_info.width * g_info.height * 4);
	g_module->draw(g_module->instance);

	const char* title = g_module->get_title(g_module->instance);
	if (title && !same_text(title, g_title)) {
		copy_text(g_title, title, sizeof(g_title));
		g_api->window_set_title(g_window, g_title);
	}
	g_api->window_present(g_window, 0, 0, 0, 0);
}

static void close_app() {
	g_api->window_destroy(g_window);
	g_api->exit_program(0);
}

static void toggle_maximize() {
	if (!g_module->set_maximized) return;
	bool maximized = (g_info.flags & RITOS_WINDOW_MAXIMIZED) != 0;
	g_api->window_set_state(g_window, maximized ? RITOS_WINDOW_RESTORE : RITOS_WINDOW_MAXIMIZE);
}

static void show_window_menu(int x, int y) {
	bool maximized = (g_info.flags & RITOS_WINDOW_MAXIMIZED) != 0;
	bool can_maximize = g_module->set_maximized != nullptr;
	const ritos::MenuItem items[] = {
		{ "Restore",  MENU_RESTORE,  maximized },
		{ "Minimize", MENU_MINIMIZE, true },
		{ "Maximize", MENU_MAXIMIZE, can_maximize && !maximized },
		{ nullptr,    0,             false },
		{ "Close",    MENU_CLOSE,    true },
	};
	g_menu.open(items, 5, g_info.x + x, g_info.y + y);
}

static void menu_choice(int choice) {
	switch (choice) {
	case MENU_RESTORE:
	case MENU_MAXIMIZE:  toggle_maximize(); break;
	case MENU_MINIMIZE:  g_api->window_set_state(g_window, RITOS_WINDOW_MINIMIZE); break;
	case MENU_CLOSE:     close_app(); break;
	}
}

/* Left button pressed at (x, y) in window coordinates */
static void mouse_down(int x, int y, uint32_t time_ms) {
	if (in_caption_row(y)) {
		int w = g_info.width;
		int x_close = w - ritos::kCaptionW;
		int x_max   = x_close - ritos::kCaptionW;
		int x_min   = x_max - ritos::kCaptionW;
		if (x >= x_close) { close_app(); return; }
		if (x >= x_max)   { toggle_maximize(); return; }
		if (x >= x_min)   { g_api->window_set_state(g_window, RITOS_WINDOW_MINIMIZE); return; }

		if (time_ms - g_last_title_click < 400) {
			g_last_title_click = 0;
			toggle_maximize();
			return;
		}
		g_last_title_click = time_ms;
		g_api->window_set_state(g_window, RITOS_WINDOW_BEGIN_MOVE);
		return;
	}
	g_module->handle_click(g_module->instance, x, y);
	redraw();
}

/* ── Entry point ──────────────────────────────────────────────────────── */

extern "C" void _start(const RitOS_API* api) {
	g_api = api;
	if (api->version < 3) return;

	g_module = rbx_module_init(api, &g_host_interface);
	if (!g_module || g_module->type != RBX_MODULE_APP_WINDOW) return;
	void* app = g_module->instance;

	/* The app describes its window in 8x16 character cells */
	int x = g_module->get_x(app) * 8;
	int y = g_module->get_y(app) * 16;
	int w = g_module->get_width(app) * 8;
	int h = g_module->get_height(app) * 16;
	g_module->set_position(app, 0, 0);       /* draw at the surface origin */
	g_module->set_active(app, 1);

	const char* title = g_module->get_title(app);
	copy_text(g_title, title, sizeof(g_title));
	g_live = same_text(g_title, "Clock") || same_text(g_title, "System Monitor");

	ritos_window_spec spec;
	spec.x = x; spec.y = y; spec.width = w; spec.height = h;
	spec.layer = RITOS_LAYER_NORMAL;
	spec.flags = RITOS_WINDOW_VISIBLE | RITOS_WINDOW_SHADOW | RITOS_WINDOW_RESIZABLE;
	spec.title = g_title;
	g_window = api->window_create(&spec);
	if (g_window < 0) api->exit_program(1);      /* not enough memory for a window */
	api->window_begin_paint(g_window, 0, 0);
	redraw();

	ritos_event ev;
	for (;;) {
		if (!api->wait_event(&ev, g_live ? 1000 : 0)) {
			redraw();                         /* live apps: once a second */
			continue;
		}
		if (g_menu.owns(ev.window)) {
			int choice = g_menu.handle_event(ev);
			if (choice >= 0) menu_choice(choice);
			continue;
		}
		if (ev.window != g_window) continue;
		switch (ev.type) {
		case RITOS_EVENT_MOUSE_DOWN:
			g_pointer_x = ev.x; g_pointer_y = ev.y;
			if (ev.key & 1) mouse_down(ev.x, ev.y, ev.time_ms);
			else if ((ev.key & 2) && in_caption_row(ev.y)) show_window_menu(ev.x, ev.y);
			break;
		case RITOS_EVENT_MOUSE_MOVE: {
			bool was = in_caption_row(g_pointer_y);
			g_pointer_x = ev.x; g_pointer_y = ev.y;
			if (was || in_caption_row(ev.y)) redraw();      /* caption hover */
			break;
		}
		case RITOS_EVENT_MOUSE_LEAVE: {
			bool was = in_caption_row(g_pointer_y);
			g_pointer_x = g_pointer_y = -1;
			if (was) redraw();
			break;
		}
		case RITOS_EVENT_KEY:
			g_module->handle_key(app, (char)ev.key);
			redraw();
			break;
		case RITOS_EVENT_FOCUS:
		case RITOS_EVENT_BLUR:
			g_module->set_active(app, ev.type == RITOS_EVENT_FOCUS ? 1 : 0);
			redraw();
			break;
		case RITOS_EVENT_RESIZE: {
			/* Maximize / restore go through the app (it remembers its
			 * size); a size the user dragged is applied directly */
			ritos::Window* window = static_cast<ritos::Window*>(app);
			bool was_maximized = window->is_maximized();
			if (g_module->set_maximized && (ev.key == 1) != was_maximized)
				g_module->set_maximized(app, ev.key ? 1 : 0);
			window->set_size(ev.x / 8, ev.y / 16);
			g_module->set_position(app, 0, 0);
			redraw();
			break;
		}
		case RITOS_EVENT_CLOSE:
			close_app();
			break;
		default:
			break;
		}
	}
}
