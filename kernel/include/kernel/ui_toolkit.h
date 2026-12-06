/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef KERNEL_UI_TOOLKIT_H
#define KERNEL_UI_TOOLKIT_H

/*
 * The UI toolkit: windows with system title bars and ready-made controls
 * (labels, buttons, text boxes, lists, ...), all drawn and operated by the
 * kernel in the system style. Programs only describe their interface and
 * receive meaningful events ("button 3 was clicked"); they never touch
 * pixels except inside a canvas control, and then only through drawing
 * calls.
 *
 * The program-facing functions are the version 4 entries of RitOS_API
 * (see <rit/ritos_api.h> and the SDK header <ritos.h>).
 */

#include <stdint.h>
#include <rit/ritos_api.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ── Called by programs (through the system gate) ─────────────────────── */
int  ui_window_create(const char* title, int width, int height, uint32_t flags);
int  ui_create(int window, int type, int x, int y, int w, int h, const char* text);
void ui_destroy(int window, int control);
int  ui_set(int window, int control, int property, int value);
int  ui_get(int window, int control, int property);
int  ui_set_text(int window, int control, const char* text);
int  ui_append_text(int window, int control, const char* text);
int  ui_get_text(int window, int control, char* out, int max);
int  ui_list_add(int window, int control, const char* text, const char* detail, int icon);
int  ui_set_image(int window, int control, const uint32_t* argb, int w, int h);
int  ui_canvas_begin(int window, int control);
void ui_canvas_end(int window, int control);
int  ui_menu(int window, const ritos_menu_item* items, int count, int x, int y);
int  ui_dialog(int window, const char* title, const char* text, const char* buttons);

/* Drawing target of the current process when it is a canvas (0 = none) */
int  ui_canvas_target(int window, int control, uint32_t** pixels, int* w, int* h);

/* ── Called by the window server (kernel only) ────────────────────────── */
void ui_pointer(int window, int x, int y, uint8_t buttons, uint8_t pressed,
                uint8_t released, int moved);
void ui_leave(int window);
void ui_key(int window, uint32_t key);
void ui_wheel(int window, int x, int y, int delta);
void ui_focus_changed(int window, int focused);
void ui_resized(int window);
void ui_dismiss(int window);
void ui_window_gone(int window);
void ui_tick(void);                       /* caret blink etc.           */
void ui_render_pending(void);
/* Light (0) or dark (1) theme for every toolkit window */
int  ui_get_theme(void);
void ui_set_theme(int dark);
/* The system clipboard (text) */
int  ui_clipboard_set(const char* text, int length);
int  ui_clipboard_get(char* out, int max);
/* The program is about to wait for events: draw and show its windows */
void ui_program_idle(int pid);             /* paint windows that changed */
uint32_t ui_next_tick_ms(uint32_t fallback);

/* ── Window server functions the toolkit uses ─────────────────────────── */
int  ws_create(int pid, const ritos_window_spec* spec, uint32_t internal_flags);
void ws_destroy(int id);
int  ws_surface(int id, uint32_t** pixels, int* width, int* height);
void ws_present(int id, int x, int y, int w, int h);
void ws_push(int id, uint32_t type, int x, int y, uint32_t buttons, uint32_t key);
int  ws_window_pid(int id);
uint32_t ws_window_flags(int id);
void ws_window_rect(int id, int* x, int* y, int* w, int* h);
void ws_begin_move(int id);
void ws_action(int id, int action);
void ws_move(int id, int x, int y);
void ws_pointer(int* x, int* y, uint8_t* buttons);
int  ws_focused_window(void);
void ws_title_changed(int id);

#ifdef __cplusplus
}
#endif

#endif
