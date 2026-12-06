/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RITOS_H
#define RITOS_H

/*
 * <ritos.h> - everything a RitOS program needs.
 *
 * A program includes this header, writes `int main(void)` and links with
 * the SDK runtime (see sdk/README.md). It never touches memory, the screen
 * or devices directly: windows, controls, files, time and other programs
 * are all reached through the functions below, which ask the system to do
 * the work.
 *
 * Quick start:
 *
 *     #include <ritos.h>
 *
 *     int main(void) {
 *         int win = ui_window("Hello", 360, 160, 0);
 *         ui_label(win, 24, 24, 312, 24, "Hello from RitOS!");
 *         int ok = ui_button(win, 24, 72, 120, 32, "Close");
 *         ui_set(win, ok, UI_PROP_STYLE, UI_STYLE_ACCENT);
 *         ritos_event e;
 *         while (ui_wait(&e, 0)) {
 *             if (e.type == RITOS_EVENT_CLOSE) break;
 *             if (e.type == UI_EVENT_CLICK && e.x == ok) break;
 *         }
 *         return 0;
 *     }
 */

#include <ritos_api.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The system interface table (set up by the runtime before main runs).
 * Every field is one system call; the functions below are friendlier
 * ways to use it. */
extern const struct RitOS_API* ritos;

/* ── Program ──────────────────────────────────────────────────────────── */

void   rt_exit(int code) __attribute__((noreturn));
void   rt_yield(void);
size_t rt_heap_in_use(void);

static inline uint32_t rt_uptime_ms(void)         { return ritos->uptime_ms(); }
static inline void     rt_sleep_ms(uint32_t ms)   { ritos->sleep_ms(ms); }
/* Start a program by name ("Calculator") or path ("/apps/game.rbx").
 * Returns its process id, or -1. */
static inline int      rt_launch(const char* name_or_path) { return ritos->spawn(name_or_path); }

/* Start a program with an argument, e.g. rt_open_with("Text Editor", path) */
static inline int      rt_open_with(const char* program, const char* argument) { return ritos->spawn_with(program, argument); }
/* The argument this program was started with ("" if none) */
static inline int      rt_argument(char* out, int max) { return ritos->program_argument(out, max); }

static inline void rt_time(int* hour, int* minute, int* second) { ritos->get_time(hour, minute, second); }
static inline void rt_date(int* year, int* month, int* day)     { ritos->get_date(year, month, day); }

static inline int  rt_sysinfo(ritos_sysinfo* out)                { return ritos->sysinfo(out); }
static inline int  rt_processes(ritos_process_info* out, int max) { return ritos->process_list(out, max); }
static inline int  rt_end_process(int pid)                        { return ritos->process_kill(pid); }
static inline void rt_shutdown(void) { ritos->shutdown(); }
static inline void rt_reboot(void)   { ritos->reboot(); }

/* ── Memory (the program's own heap) ──────────────────────────────────── */

void* malloc(size_t size);
void* calloc(size_t count, size_t size);
void* realloc(void* pointer, size_t size);
void  free(void* pointer);

/* ── Text ─────────────────────────────────────────────────────────────── */

void*  memset(void* dst, int value, size_t n);
void*  memcpy(void* dst, const void* src, size_t n);
void*  memmove(void* dst, const void* src, size_t n);
int    memcmp(const void* a, const void* b, size_t n);
size_t strlen(const char* s);
int    strcmp(const char* a, const char* b);
int    strncmp(const char* a, const char* b, size_t n);
char*  strcpy(char* dst, const char* src);
char*  strncpy(char* dst, const char* src, size_t n);
char*  strcat(char* dst, const char* src);
char*  strchr(const char* s, int c);
char*  strrchr(const char* s, int c);
char*  strstr(const char* haystack, const char* needle);
char*  strdup(const char* s);

/* Bounded copy that always ends the text: returns strlen(src) */
size_t rt_copy(char* dst, const char* src, size_t size);
int    rt_atoi(const char* s);

/* printf-style formatting into a buffer: %d %i %u %x %X %c %s %p %%,
 * with optional '-' (left align), '0' (zero pad) and a width, and %.Nf
 * style decimals for doubles. Always ends the text; returns its length. */
int rt_format(char* out, int size, const char* format, ...);

/* ── Files ────────────────────────────────────────────────────────────── *
 * Paths are absolute ("/users/ramim/documents/notes.txt"). Programs get
 * copies of file contents, never the system's own memory. */

static inline int rt_file_exists(const char* path) { return ritos->vfs_exists(path); }
/* Size in bytes, or -1 if there is no such file */
static inline int rt_file_size(const char* path)   { return ritos->vfs_size(path); }
/* Copies up to max bytes (adding a 0 when there is room); returns the
 * file's full size, or -1 */
static inline int rt_file_read(const char* path, char* buffer, int max) { return ritos->vfs_read(path, buffer, max); }
/* Creates or replaces a file */
static inline int rt_file_write(const char* path, const char* data, int length) {
	return ritos->vfs_exists(path) ? ritos->vfs_write_file(path, data, length)
	                               : ritos->vfs_create_file(path, data, length);
}
static inline int rt_file_delete(const char* path) { return ritos->vfs_delete_file(path); }
static inline int rt_file_rename(const char* from, const char* to) { return ritos->vfs_rename_file(from, to); }
/* Paths that start with prefix, each in a name_size-byte slot of names */
static inline int rt_file_list(const char* prefix, char* names, int name_size, int max) {
	return ritos->vfs_list(prefix, names, name_size, max);
}
/* The whole file in a new malloc'ed buffer (ending in 0); free() it */
char* rt_file_load(const char* path, int* length);

/* ── Windows and controls (the UI toolkit) ──────────────────────────────
 * ui_window creates an application window with a system title bar; its
 * client area is width x height. Controls are placed in client
 * coordinates. The system draws everything and sends events. */

static inline int ui_window(const char* title, int width, int height, uint32_t flags) {
	return ritos->ui_window_create(title, width, height, flags);
}
static inline int ui_create(int win, int type, int x, int y, int w, int h, const char* text) {
	return ritos->ui_create(win, type, x, y, w, h, text);
}
static inline int ui_label(int win, int x, int y, int w, int h, const char* text)     { return ui_create(win, UI_LABEL, x, y, w, h, text); }
static inline int ui_button(int win, int x, int y, int w, int h, const char* text)    { return ui_create(win, UI_BUTTON, x, y, w, h, text); }
/* text boxes and areas: the text given is the placeholder hint */
static inline int ui_textbox(int win, int x, int y, int w, int h, const char* hint)   { return ui_create(win, UI_TEXTBOX, x, y, w, h, hint); }
static inline int ui_textarea(int win, int x, int y, int w, int h, const char* hint)  { return ui_create(win, UI_TEXTAREA, x, y, w, h, hint); }
static inline int ui_list(int win, int x, int y, int w, int h)                        { return ui_create(win, UI_LIST, x, y, w, h, 0); }
static inline int ui_progress(int win, int x, int y, int w, int h)                    { return ui_create(win, UI_PROGRESS, x, y, w, h, 0); }
static inline int ui_toggle(int win, int x, int y, int w, int h, const char* text)    { return ui_create(win, UI_TOGGLE, x, y, w, h, text); }
static inline int ui_image(int win, int x, int y, int w, int h)                       { return ui_create(win, UI_IMAGE, x, y, w, h, 0); }
static inline int ui_canvas(int win, int x, int y, int w, int h)                      { return ui_create(win, UI_CANVAS, x, y, w, h, 0); }
static inline int ui_card(int win, int x, int y, int w, int h)                        { return ui_create(win, UI_CARD, x, y, w, h, 0); }
static inline int ui_separator(int win, int x, int y, int w, int h)                   { return ui_create(win, UI_SEPARATOR, x, y, w, h, 0); }

static inline void ui_destroy(int win, int control)                 { ritos->ui_destroy(win, control); }
static inline int  ui_set(int win, int control, int property, int value) { return ritos->ui_set(win, control, property, value); }
static inline int  ui_get(int win, int control, int property)       { return ritos->ui_get(win, control, property); }
/* control 0 is the window itself: its title */
static inline int  ui_set_text(int win, int control, const char* text)    { return ritos->ui_set_text(win, control, text); }
static inline int  ui_append_text(int win, int control, const char* text) { return ritos->ui_append_text(win, control, text); }
static inline int  ui_get_text(int win, int control, char* out, int max)  { return ritos->ui_get_text(win, control, out, max); }
static inline int  ui_list_add(int win, int list, const char* text, const char* detail, int icon) {
	return ritos->ui_list_add(win, list, text, detail, icon);
}
static inline int  ui_list_clear(int win, int list)                  { return ritos->ui_set(win, list, UI_PROP_CLEAR, 1); }
static inline int  ui_set_image(int win, int control, const uint32_t* argb, int w, int h) {
	return ritos->ui_set_image(win, control, argb, w, h);
}
/* Shortcuts for common properties */
static inline void ui_style(int win, int control, uint32_t style)   { ritos->ui_set(win, control, UI_PROP_STYLE, (int)style); }
static inline void ui_anchor(int win, int control, uint32_t anchor) { ritos->ui_set(win, control, UI_PROP_ANCHOR, (int)anchor); }
static inline void ui_show(int win, int control, int visible)       { ritos->ui_set(win, control, UI_PROP_VISIBLE, visible); }
static inline void ui_enable(int win, int control, int enabled)     { ritos->ui_set(win, control, UI_PROP_ENABLED, enabled); }
static inline void ui_focus(int win, int control)                   { ritos->ui_set(win, control, UI_PROP_FOCUS, 1); }
static inline int  ui_value(int win, int control)                   { return ritos->ui_get(win, control, UI_PROP_VALUE); }
static inline void ui_set_value(int win, int control, int value)    { ritos->ui_set(win, control, UI_PROP_VALUE, value); }
static inline void ui_move(int win, int control, int x, int y, int w, int h) {
	ritos->ui_set(win, control, UI_PROP_X, x);
	ritos->ui_set(win, control, UI_PROP_Y, y);
	ritos->ui_set(win, control, UI_PROP_WIDTH, w);
	ritos->ui_set(win, control, UI_PROP_HEIGHT, h);
}

/* Drawing into a canvas control: everything between begin and end goes
 * into the canvas (coordinates relative to its top-left corner) */
static inline int  ui_canvas_begin(int win, int canvas) { return ritos->ui_canvas_begin(win, canvas); }
static inline void ui_canvas_end(int win, int canvas)   { ritos->ui_canvas_end(win, canvas); }

/* Pop-up menu at x, y in the window's client area (x or y < 0: at the
 * pointer). The choice arrives as UI_EVENT_MENU with x = item id. */
static inline int ui_menu(int win, const ritos_menu_item* items, int count, int x, int y) {
	return ritos->ui_menu(win, items, count, x, y);
}
/* Message box: buttons are "|"-separated, the first is the default.
 * The answer arrives as UI_EVENT_DIALOG: x = button index (-1: closed),
 * y = the id returned here. */
static inline int ui_dialog(int win, const char* title, const char* text, const char* buttons) {
	return ritos->ui_dialog(win, title, text, buttons);
}

static inline void ui_window_state(int win, int action) { ritos->window_set_state(win, action); }
static inline void ui_close_window(int win)             { ritos->window_destroy(win); }

/* Waits for the next event of any of the program's windows; timeout_ms 0
 * waits forever. Returns 0 on timeout. */
static inline int ui_wait(ritos_event* event, uint32_t timeout_ms) {
	return ritos->wait_event(event, timeout_ms);
}

/* ── Drawing (inside ui_canvas_begin / ui_canvas_end) ─────────────────── */

static inline void gfx_clear(uint32_t argb) { ritos->fb_clear(argb); }
static inline void gfx_rect(int x, int y, int w, int h, uint32_t argb) { ritos->fb_fill_rect_blend(x, y, w, h, argb); }
static inline void gfx_round_rect(int x, int y, int w, int h, int r, uint32_t argb) { ritos->fb_fill_rounded_rect(x, y, w, h, r, argb); }
static inline void gfx_round_outline(int x, int y, int w, int h, int r, uint32_t argb) { ritos->fb_stroke_rounded_rect(x, y, w, h, r, argb); }
static inline void gfx_circle(int cx, int cy, int r, uint32_t argb) { ritos->fb_fill_circle(cx, cy, r, argb); }
static inline void gfx_line(int x0, int y0, int x1, int y1, int thickness, uint32_t argb) { ritos->fb_draw_line(x0, y0, x1, y1, thickness, argb); }
static inline void gfx_gradient_v(int x, int y, int w, int h, uint32_t top, uint32_t bottom) { ritos->fb_fill_grad_v(x, y, w, h, top, bottom); }
static inline void gfx_gradient_h(int x, int y, int w, int h, uint32_t left, uint32_t right) { ritos->fb_fill_grad_h(x, y, w, h, left, right); }
static inline void gfx_image(const uint32_t* argb, int x, int y, int w, int h) { ritos->fb_blit_argb(argb, x, y, w, h); }
static inline void gfx_image_scaled(const uint32_t* argb, int sw, int sh, int x, int y, int w, int h) { ritos->fb_blit_argb_scaled(argb, sw, sh, x, y, w, h); }
static inline void gfx_text(const char* text, int x, int y, int font, uint32_t argb) { ritos->fb_draw_text(text, x, y, font, argb); }
static inline int  gfx_text_width(const char* text, int font) { return ritos->fb_text_width(text, font); }
static inline int  gfx_font_height(int font) { return ritos->fb_font_height(font); }

/* ── Theme, clipboard, display (API version 5) ───────────────────────── */

/* 1 when the system is in dark mode. When it changes, every window gets
 * RITOS_EVENT_SETTINGS_CHANGED: redraw canvases then. */
static inline int  rt_dark_mode(void)          { return ritos->theme_get(); }
static inline void rt_set_dark_mode(int dark)  { ritos->theme_set(dark); }

/* Text clipboard shared by all programs (text boxes use it for Ctrl+C,
 * Ctrl+X and Ctrl+V on their own) */
static inline int rt_clipboard_set(const char* text, int length) { return ritos->clipboard_set(text, length); }
/* Copies up to max-1 bytes and a 0; returns the clipboard's full length */
static inline int rt_clipboard_get(char* out, int max) { return ritos->clipboard_get(out, max); }

/* Screen sizes the display offers, the current mode and changing it.
 * scale is the interface size in percent (100, 125, 150, 175, 200). */
static inline int rt_display_modes(ritos_display_mode* out, int max) { return ritos->display_modes(out, max); }
static inline int rt_display(ritos_display_mode* out) { return ritos->display_get(out); }
static inline int rt_set_display(int width, int height, int scale) { return ritos->display_set(width, height, scale); }

/* ── Open and Save dialogs (API version 6) ───────────────────────────── */

/* Shows the system's file picker. The answer arrives as UI_EVENT_FILE:
 * e.x is the id returned here, e.y is 1 when a file was chosen (then read
 * the path with rt_file_dialog_result) and 0 when the user cancelled.
 * folder: where the picker starts (0: Documents); name: the suggested
 * file name for Save (0: none). */
static inline int ui_open_dialog(int win, const char* title, const char* folder) {
	return ritos->file_dialog(win, RITOS_FILE_OPEN, title, folder, 0);
}
static inline int ui_save_dialog(int win, const char* title, const char* folder, const char* name) {
	return ritos->file_dialog(win, RITOS_FILE_SAVE, title, folder, name);
}
static inline int rt_file_dialog_result(int id, char* out, int max) { return ritos->file_dialog_result(id, out, max); }

/* ── Network (API v7) ────────────────────────────────────────────────── */

/* Card, cable and address (see ritos_net_info) */
static inline int rt_net_info(ritos_net_info* out) { return ritos->net_info(out); }
/* "example.com" or "10.0.2.2" to an address; 0 on success */
static inline int rt_resolve(const char* host, uint32_t* address) { return ritos->net_resolve(host, address); }
/* TCP connection: a handle > 0, or -1 */
static inline int rt_connect(uint32_t address, int port, int timeout_ms) { return ritos->net_connect(address, port, timeout_ms); }
static inline int rt_send(int handle, const void* data, int length) { return ritos->net_send(handle, data, length); }
/* Bytes, or RITOS_NET_CLOSED / RITOS_NET_ERROR / RITOS_NET_TIMEOUT */
static inline int rt_receive(int handle, void* out, int max, int timeout_ms) { return ritos->net_receive(handle, out, max, timeout_ms); }
static inline int rt_close(int handle) { return ritos->net_close(handle); }
/* Round trip in ms, or -1 */
static inline int rt_ping(uint32_t address, int timeout_ms) { return ritos->net_ping(address, timeout_ms); }
/* "a.b.c.d" */
static inline void rt_ip_text(uint32_t address, char* out, int max) {
	const uint8_t* b = (const uint8_t*)&address;
	rt_format(out, max, "%d.%d.%d.%d", b[0], b[1], b[2], b[3]);
}
/* Hardware found: "kind|name|detail" lines */
static inline int rt_devices(char* out, int max) { return ritos->device_list(out, max); }

/* ── Wallpapers ───────────────────────────────────────────────────────── */

static inline int  rt_wallpaper_count(void)     { return ritos->wallpaper_count(); }
static inline int  rt_wallpaper(void)           { return ritos->wallpaper_get(); }
static inline void rt_set_wallpaper(int index)  { ritos->wallpaper_set(index); }
static inline int  rt_wallpaper_preview(int index, uint32_t* out, int w, int h) { return ritos->wallpaper_thumbnail(index, out, w, h); }

#ifdef __cplusplus
}
#endif

#endif
