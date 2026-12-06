#ifndef RITOS_API_H
#define RITOS_API_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Version 2 adds time, waiting and system information at the end of the
 * table; version 3 adds windows, events and starting programs. New fields
 * are only ever appended, so older programs keep working. */
#define RITOS_API_VERSION 3

/* ── Windows (version 3) ─────────────────────────────────────────────────
 * Every program draws into its own window surface; the system compositor
 * puts the surfaces on screen. Layers stack bottom to top. */
#define RITOS_LAYER_BACKGROUND 0   /* desktop wallpaper and icons      */
#define RITOS_LAYER_NORMAL     1   /* application windows              */
#define RITOS_LAYER_PANEL      2   /* taskbar: always above apps       */
#define RITOS_LAYER_POPUP      3   /* menus: above everything          */

/* Window flags (ritos_window_spec.flags, ritos_window_info.flags) */
#define RITOS_WINDOW_VISIBLE   0x01u
#define RITOS_WINDOW_MINIMIZED 0x02u
#define RITOS_WINDOW_MAXIMIZED 0x04u
#define RITOS_WINDOW_FOCUSED   0x08u
#define RITOS_WINDOW_SHADOW    0x10u   /* soft drop shadow, rounded corners */
#define RITOS_WINDOW_OPAQUE    0x20u   /* no transparent pixels: faster    */
#define RITOS_WINDOW_RESIZABLE 0x40u   /* edges can be dragged (apps)      */
#define RITOS_WINDOW_NO_INPUT  0x80u   /* clicks pass through (tooltips)   */

/* Actions for window_set_state */
#define RITOS_WINDOW_SHOW       1
#define RITOS_WINDOW_HIDE       2
#define RITOS_WINDOW_MINIMIZE   3
#define RITOS_WINDOW_ACTIVATE   4   /* restore if minimized, raise, focus */
#define RITOS_WINDOW_TOGGLE     5   /* taskbar click: activate or minimize */
#define RITOS_WINDOW_MAXIMIZE   6
#define RITOS_WINDOW_RESTORE    7   /* leave the maximized state          */
#define RITOS_WINDOW_BEGIN_MOVE 8   /* follow the pointer until release   */
#define RITOS_WINDOW_CLOSE      9   /* ask the owner to close             */

typedef struct ritos_window_spec {
	int         x, y, width, height;   /* screen position and size, pixels */
	int         layer;                 /* RITOS_LAYER_*                    */
	uint32_t    flags;                 /* RITOS_WINDOW_VISIBLE | ...       */
	const char* title;
} ritos_window_spec;

typedef struct ritos_window_info {
	int       x, y, width, height;
	uint32_t* pixels;                  /* width*height ARGB, row after row */
	uint32_t  flags;
} ritos_window_info;

typedef struct ritos_window_entry {
	int      id;
	int      pid;
	int      layer;
	uint32_t flags;
	char     title[48];
	char     program[64];              /* path of the .rbx that owns it    */
} ritos_window_entry;

/* Events (wait_event) */
#define RITOS_EVENT_MOUSE_MOVE      1   /* x, y in window coordinates      */
#define RITOS_EVENT_MOUSE_DOWN      2   /* buttons: now held; key: changed */
#define RITOS_EVENT_MOUSE_UP        3
#define RITOS_EVENT_MOUSE_LEAVE     4
#define RITOS_EVENT_KEY             5   /* key: character                  */
#define RITOS_EVENT_FOCUS           6
#define RITOS_EVENT_BLUR            7
#define RITOS_EVENT_RESIZE          8   /* x, y: new size; key: 1 if maximized,
                                           0 restored or resized by the user */
#define RITOS_EVENT_CLOSE           9   /* the user asked to close         */
#define RITOS_EVENT_WINDOWS_CHANGED 10  /* (panels) the window list changed */
#define RITOS_EVENT_DISMISS         11  /* (popups) clicked elsewhere      */

typedef struct ritos_event {
	uint32_t type;
	int      window;
	int      x, y;
	uint32_t buttons;
	uint32_t key;
	uint32_t time_ms;
} ritos_event;

struct RitOS_API {
	uint32_t version;

	// Print / Screen APIs
	void (*print)(const char* text);
	void (*println)(const char* text);
	void (*clear_screen)(void);
	void (*set_color)(uint8_t fg, uint8_t bg);
	void (*draw_char)(char c, uint8_t fg, uint8_t bg, int x, int y);
	
	// Mouse Driver API
	void (*init_mouse)(void);
	int (*poll_mouse)(int* x, int* y, uint8_t* buttons);

	// Power Management API
	void (*shutdown)(void);
	void (*reboot)(void);

	// Keyboard Driver API
	int (*poll_keyboard)(char* out_char);

	// System Information API
	size_t (*get_heap_usage)(void);
	void (*get_time)(int* hour, int* min, int* sec);
	void (*get_date)(int* year, int* month, int* day);

	// VFS APIs
	int (*vfs_exists)(const char* name);
	int (*vfs_create_file)(const char* name, const char* content, int length);
	const char* (*vfs_read_file)(const char* name, int* out_length);
	int (*vfs_write_file)(const char* name, const char* content, int length);
	int (*vfs_delete_file)(const char* name);
	int (*vfs_rename_file)(const char* old_name, const char* new_name);
	int (*vfs_get_file_list)(const char* names[], int max_files);

	// Double buffering
	void (*enable_double_buffer)(int enable);
	void (*flush)(void);

	// Dynamic loader
	void* (*load_rbx)(const char* filepath);

	// Memory Allocation
	void* (*kmalloc)(size_t size);
	void (*kfree)(void* ptr);

	// App Launching
	void (*launch_app)(const char* title);
	void (*register_launch_handler)(void (*handler)(const char* title));

	// Screen Buffer Access
	uint16_t* (*get_screen_buffer)(void);

	// ── Framebuffer pixel API ───────────────────────────────────────────────
	void (*fb_fill_rect)(int x, int y, int w, int h, uint32_t argb);
	void (*fb_fill_rect_blend)(int x, int y, int w, int h, uint32_t argb);
	void (*fb_blit_argb)(const uint32_t* pixels, int x, int y, int w, int h);
	void (*fb_draw_string_px)(const char* text, uint32_t fg, uint32_t bg,
	                          int x, int y, int transparent_bg);
	void (*fb_fill_grad_v)(int x, int y, int w, int h,
	                       uint32_t top, uint32_t bot);
	void (*fb_fill_grad_h)(int x, int y, int w, int h,
	                       uint32_t left, uint32_t right);
	void (*fb_fill_rounded_rect)(int x, int y, int w, int h, int r,
	                             uint32_t argb);
	void (*fb_fill_circle)(int cx, int cy, int r, uint32_t argb);
	void (*fb_draw_hline_px)(int x, int y, int w, uint32_t argb);
	void (*fb_flush_px)(void);
	int  (*fb_get_width)(void);
	int  (*fb_get_height)(void);
	int  (*fb_is_available)(void);

	// Pixel-precise mouse polling (x: 0..1023, y: 0..767)
	int (*poll_mouse_px)(int* x, int* y, uint8_t* buttons);

	// ── Real storage (physical disk + on-disk filesystem) ──────────────────
	/* Describe the detected disk and filesystem; 1 if operable FAT volume */
	int (*storage_describe)(char* out, int out_max);
	/* Import the volume's root directory into /volumes/Disk; returns count */
	int (*storage_import)(void);
	/* Write a VFS file out to the physical disk root; 1 on success */
	int (*storage_export)(const char* vfs_path);

	// ── Modern UI additions ─────────────────────────────────────────────────
	/* Nearest-neighbour scaled blit (alpha-blended) */
	void (*fb_blit_argb_scaled)(const uint32_t* src, int sw, int sh,
	                            int dx, int dy, int dw, int dh);
	/* Integer-scaled text, transparent background (for headings) */
	void (*fb_draw_string_scaled)(const char* text, uint32_t fg,
	                              int x, int y, int scale);
	/* Draw the embedded wallpaper over the whole back buffer; 0 = none */
	int (*fb_draw_wallpaper)(void);

	// ── Cursor overlay (stamped into VRAM at flush; cheap to move) ─────────
	void (*fb_set_cursor_image)(const uint32_t* argb, int w, int h);
	void (*fb_set_cursor_pos)(int x, int y);

	// ── Storage CRUD (FAT16/32 root directory on the physical disk) ────────
	/* Delete a file on the disk by 8.3 name; 1 on success */
	int (*storage_delete)(const char* name);
	/* Rename a file on the disk (8.3 names); 1 on success */
	int (*storage_rename)(const char* old_name, const char* new_name);

	// ── Instrument Sans text engine (antialiased, proportional) ────────────
	/* x,y is the top-left of the line box; font is a RITOS_FONT_* id */
	void (*fb_draw_text)(const char* text, int x, int y, int font, uint32_t argb);
	int  (*fb_text_width)(const char* text, int font);
	int  (*fb_font_height)(int font);

	// ── Anti-aliased shape extras ───────────────────────────────────────────
	/* 1px AA outline of a rounded rect (colour may carry alpha) */
	void (*fb_stroke_rounded_rect)(int x, int y, int w, int h, int r,
	                               uint32_t argb);
	/* Soft analytic drop shadow around (outside) a rounded rect */
	void (*fb_shadow_rounded_rect)(int x, int y, int w, int h, int r,
	                               int blur, uint32_t argb);

	// ── Version 2: time, waiting, system information ───────────────────────
	/* Milliseconds since boot */
	uint32_t (*uptime_ms)(void);
	/* Give the CPU to other programs for at least this long */
	void (*sleep_ms)(uint32_t milliseconds);
	/* Sleep until keyboard/mouse input arrives or the timeout passes
	 * (0 = wait forever). Returns 1 when woken by input. */
	int (*wait_for_input)(uint32_t timeout_ms);
	/* RAM in bytes: usable at boot / currently free for programs */
	uint32_t (*memory_total)(void);
	uint32_t (*memory_free)(void);
	/* Busy share of the CPU over the last second, 0..1000 */
	uint32_t (*cpu_load_permille)(void);
	/* Running programs */
	int (*process_count)(void);

	// ── Version 3: windows, events, programs ──────────────────────────────
	/* Create a window; returns its id or -1 */
	int  (*window_create)(const ritos_window_spec* spec);
	void (*window_destroy)(int id);
	/* Position, size and the address of the window's pixels */
	int  (*window_info)(int id, ritos_window_info* out);
	/* Send all following drawing calls into this window. origin is the
	 * screen point the drawing coordinates are relative to (0,0 = the
	 * window's own top-left corner). */
	int  (*window_begin_paint)(int id, int origin_x, int origin_y);
	/* Show what was drawn; w/h 0 means the whole window */
	void (*window_present)(int id, int x, int y, int w, int h);
	int  (*window_set_state)(int id, int action);
	void (*window_set_title)(int id, const char* title);
	int  (*window_move)(int id, int x, int y);
	/* All windows, oldest first; returns the count */
	int  (*window_list)(ritos_window_entry* out, int max);
	/* Next event for this program; timeout 0 waits forever. 1 = got one */
	int  (*wait_event)(ritos_event* out, uint32_t timeout_ms);
	/* Start a program by path or app name; an open app is brought to the
	 * front instead. Returns the process id or -1. */
	int  (*spawn)(const char* name_or_path);
	void (*exit_program)(int code);
};

/* System font faces (Instrument Sans, baked at build time) */
#define RITOS_FONT_SMALL      0   /* Regular 13px — captions, status  */
#define RITOS_FONT_BODY       1   /* Regular 15px — default UI text   */
#define RITOS_FONT_BODY_BOLD  2   /* SemiBold 15px — emphasis         */
#define RITOS_FONT_TITLE      3   /* Medium 14px — titlebars, buttons */
#define RITOS_FONT_H2         4   /* SemiBold 21px — headings         */
#define RITOS_FONT_H1         5   /* SemiBold 38px — hero numbers     */

#ifdef __cplusplus
}
#endif

#endif
