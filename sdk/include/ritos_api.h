/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RITOS_API_H
#define RITOS_API_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Version 2 adds time, waiting and system information at the end of the
 * table; version 3 adds windows, events and starting programs; version 4
 * adds the UI toolkit, copied file access and process management. New
 * fields are only ever appended, so older programs keep working.
 *
 * Every field is one system call: its number is the field's position in
 * the table. Programs normally use the friendly functions in <ritos.h>
 * (the SDK header) instead of the table. */
#define RITOS_API_VERSION 7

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
#define RITOS_WINDOW_DECORATED 0x100u  /* (system) title bar drawn by the OS */
#define RITOS_WINDOW_UI        0x200u  /* (system) managed by the UI toolkit */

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
#define RITOS_EVENT_MOUSE_WHEEL     12  /* key: notches, positive = down   */
#define RITOS_EVENT_SETTINGS_CHANGED 13 /* (desktop, panels) wallpaper or
                                           another system setting changed */

/* UI toolkit events. For control events x is the control id and y the
 * control's new value. */
#define UI_EVENT_CLICK              32  /* a button was pressed             */
#define UI_EVENT_CHANGE             33  /* text, toggle or selection changed */
#define UI_EVENT_SUBMIT             34  /* Enter in a text box; list item opened */
#define UI_EVENT_POINTER_DOWN       35  /* canvas: key = control, x/y inside it */
#define UI_EVENT_POINTER_MOVE       36
#define UI_EVENT_POINTER_UP         37
#define UI_EVENT_MENU               38  /* x: id of the chosen menu item    */
#define UI_EVENT_DIALOG             39  /* x: button index, y: dialog id    */
#define UI_EVENT_FILE               41  /* Open/Save dialog answered: x request id,
                                           y 1 chosen (path: file_dialog_result)
                                           or 0 cancelled                  */
#define UI_EVENT_CONTEXT            40  /* right click: x control, y list row
                                           (selected first) or -1          */

typedef struct ritos_event {
	uint32_t type;
	int      window;
	int      x, y;
	uint32_t buttons;
	uint32_t key;
	uint32_t time_ms;
} ritos_event;

/* ── Keys (RITOS_EVENT_KEY, key field) ─────────────────────────────────── */
#define RITOS_KEY_BACKSPACE   '\b'
#define RITOS_KEY_TAB         '\t'
#define RITOS_KEY_ENTER       '\n'
#define RITOS_KEY_ESCAPE      27
#define RITOS_KEY_LEFT        0x1C
#define RITOS_KEY_RIGHT       0x1D
#define RITOS_KEY_UP          0x1E
#define RITOS_KEY_DOWN        0x1F
#define RITOS_KEY_HOME        0x0E
#define RITOS_KEY_END         0x0F
#define RITOS_KEY_PAGE_UP     0x10
#define RITOS_KEY_PAGE_DOWN   0x11
#define RITOS_KEY_DELETE      0x7F
#define RITOS_KEY_CTRL(letter) (0x80 + ((letter) - 'a' + 1))  /* Ctrl+letter */
#define RITOS_KEY_SUPER       0x12    /* Windows key (the desktop opens the start menu) */
#define RITOS_KEY_SHIFT       0x1000  /* flag: Shift held with an arrow, Home, End,
                                         Page Up or Page Down                   */

/* ── UI toolkit (version 4) ─────────────────────────────────────────────── */

/* ui_window_create flags */
#define UI_WINDOW_RESIZABLE    0x01u
#define UI_WINDOW_NO_MAXIMIZE  0x02u
#define UI_WINDOW_HIDDEN       0x04u   /* create hidden, show with window_set_state */

/* Control types */
#define UI_LABEL      1
#define UI_BUTTON     2
#define UI_TEXTBOX    3   /* one line of editable text            */
#define UI_TEXTAREA   4   /* many lines, scrolls                  */
#define UI_LIST       5   /* rows with icon, text and detail      */
#define UI_PROGRESS   6   /* value 0..max (max defaults to 100)   */
#define UI_TOGGLE     7   /* on/off switch with a label           */
#define UI_IMAGE      8   /* ARGB picture, scaled to fit          */
#define UI_CANVAS     9   /* the program draws into it            */
#define UI_CARD       10  /* rounded panel to group controls      */
#define UI_SEPARATOR  11  /* thin line                            */

/* Properties (ui_set / ui_get) */
#define UI_PROP_VALUE    1   /* progress, toggle, list selection (-1 none) */
#define UI_PROP_STYLE    2   /* UI_STYLE_* / UI_TEXT_* flags             */
#define UI_PROP_ANCHOR   3   /* UI_ANCHOR_* flags                        */
#define UI_PROP_VISIBLE  4
#define UI_PROP_ENABLED  5
#define UI_PROP_FOCUS    6   /* set: give keyboard focus; get: has focus */
#define UI_PROP_X        7
#define UI_PROP_Y        8
#define UI_PROP_WIDTH    9
#define UI_PROP_HEIGHT   10
#define UI_PROP_MAX      11  /* progress maximum                         */
#define UI_PROP_COUNT    12  /* get: number of list items / text length  */
#define UI_PROP_CLEAR    13  /* set: remove all list items / all text    */
#define UI_PROP_SCROLL   14  /* first visible line or row                */
#define UI_PROP_COLOR    15  /* ARGB override (label text, card, canvas background) */
#define UI_PROP_CARET    16  /* text cursor position (characters)        */

/* Text styles: one role in the low 4 bits ... */
#define UI_TEXT_BODY         0x0000
#define UI_TEXT_CAPTION      0x0001
#define UI_TEXT_STRONG       0x0002
#define UI_TEXT_SUBTITLE     0x0003
#define UI_TEXT_TITLE        0x0004
#define UI_TEXT_DISPLAY      0x0005
#define UI_TEXT_MONO         0x0006
#define UI_TEXT_SMALL        0x0007
/* ... combined with flags */
#define UI_TEXT_SECONDARY    0x0010
#define UI_TEXT_ACCENT       0x0020
#define UI_ALIGN_CENTER      0x0040
#define UI_ALIGN_RIGHT       0x0080
#define UI_TEXT_WRAP         0x0100
#define UI_STYLE_ACCENT      0x0200  /* button: filled accent colour      */
#define UI_STYLE_SUBTLE      0x0400  /* button: no background until hover */
#define UI_STYLE_NAV         0x0800  /* list: navigation pane look        */
#define UI_STYLE_READ_ONLY   0x1000  /* text box/area                     */
#define UI_STYLE_DARK        0x2000  /* text area: terminal look          */
#define UI_STYLE_COVER       0x4000  /* image: fill and crop              */
#define UI_STYLE_DANGER      0x8000  /* button: red                       */
#define UI_STYLE_ALT        0x10000  /* button: the darker secondary face */

/* Anchors: which window edges a control keeps its distance to. LEFT|RIGHT
 * stretches the width, TOP|BOTTOM the height, when the window resizes. */
#define UI_ANCHOR_LEFT    0x1
#define UI_ANCHOR_TOP     0x2
#define UI_ANCHOR_RIGHT   0x4
#define UI_ANCHOR_BOTTOM  0x8
#define UI_ANCHOR_ALL     0xF

/* Built-in list icons */
#define UI_ICON_NONE      0
#define UI_ICON_FOLDER    1
#define UI_ICON_FILE      2
#define UI_ICON_DOCUMENT  3
#define UI_ICON_IMAGE     4
#define UI_ICON_APP       5
#define UI_ICON_DISK      6
#define UI_ICON_HOME      7
#define UI_ICON_DESKTOP   8
#define UI_ICON_SETTINGS  9
#define UI_ICON_INFO      10
#define UI_ICON_PALETTE   11
#define UI_ICON_SYSTEM    12
#define UI_ICON_TRASH     13
#define UI_ICON_NETWORK   14
#define UI_ICON_USB       15

/* Menu items (ui_menu) */
#define UI_MENU_DISABLED  0x1u
#define UI_MENU_SEPARATOR 0x2u
#define UI_MENU_CHECKED   0x4u

typedef struct ritos_menu_item {
	const char* text;
	int         id;
	uint32_t    flags;
} ritos_menu_item;

typedef struct ritos_process_info {
	int      pid;
	char     name[32];
	uint32_t memory_kb;     /* private memory in use */
	int      windows;
} ritos_process_info;

/* A screen mode: physical size, and the scale (percent) the interface is
 * drawn at. width x height * 100 / scale is the size programs see. */
typedef struct ritos_display_mode {
	int width;
	int height;
	int scale;            /* 100, 125, 150, 175 or 200 */
} ritos_display_mode;

/* Network state. IPv4 addresses are kept as on the wire: for a.b.c.d the
 * bytes in memory are a, b, c, d (see rt_ip_text). */
typedef struct ritos_net_info {
	int      present;        /* a supported network card was found */
	int      link;           /* cable plugged in / link up          */
	int      configured;     /* has an address from DHCP            */
	int      wireless;
	uint8_t  mac[6];
	uint8_t  reserved[2];
	uint32_t address, netmask, gateway, dns;
	char     adapter[48];    /* card name                           */
	uint32_t sent, received; /* frames                              */
} ritos_net_info;

/* net_receive results besides a byte count */
#define RITOS_NET_CLOSED   0     /* the other side finished sending */
#define RITOS_NET_ERROR   -1
#define RITOS_NET_TIMEOUT -2

/* Open and Save dialogs */
#define RITOS_FILE_OPEN 1
#define RITOS_FILE_SAVE 2
#define RITOS_PATH_MAX  128

typedef struct ritos_sysinfo {
	uint32_t memory_total;  /* bytes */
	uint32_t memory_free;
	uint32_t cpu_load_permille;
	uint32_t uptime_ms;
	int      processes;
	int      screen_width, screen_height;
	char     version[16];
} ritos_sysinfo;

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

	// ── Version 4: files by copy, processes, drawing, UI toolkit ──────────
	/* Copy up to max bytes of a file into buffer; bytes copied or -1 */
	int  (*vfs_read)(const char* path, char* buffer, int max);
	/* Size of a file in bytes, -1 if it does not exist */
	int  (*vfs_size)(const char* path);
	/* Names of files starting with prefix ("" = all), each in a slot of
	 * name_size bytes; returns the count */
	int  (*vfs_list)(const char* prefix, char* names, int name_size, int max);
	int  (*process_list)(ritos_process_info* out, int max);
	/* End a program (not the desktop); 1 on success */
	int  (*process_kill)(int pid);
	/* Anti-aliased line */
	void (*fb_draw_line)(int x0, int y0, int x1, int y1, int thickness, uint32_t argb);
	/* Set every pixel of the drawing target, alpha included */
	void (*fb_clear)(uint32_t argb);
	int  (*wallpaper_count)(void);
	int  (*wallpaper_get)(void);
	void (*wallpaper_set)(int index);
	int  (*wallpaper_thumbnail)(int index, uint32_t* out, int width, int height);
	int  (*sysinfo)(ritos_sysinfo* out);
	/* UI toolkit: see <ritos.h> */
	int  (*ui_window_create)(const char* title, int width, int height, uint32_t flags);
	int  (*ui_create)(int window, int type, int x, int y, int width, int height, const char* text);
	void (*ui_destroy)(int window, int control);
	int  (*ui_set)(int window, int control, int property, int value);
	int  (*ui_get)(int window, int control, int property);
	int  (*ui_set_text)(int window, int control, const char* text);
	int  (*ui_append_text)(int window, int control, const char* text);
	int  (*ui_get_text)(int window, int control, char* out, int max);
	int  (*ui_list_add)(int window, int control, const char* text, const char* detail, int icon);
	int  (*ui_set_image)(int window, int control, const uint32_t* argb, int width, int height);
	int  (*ui_canvas_begin)(int window, int control);
	void (*ui_canvas_end)(int window, int control);
	int  (*ui_menu)(int window, const ritos_menu_item* items, int count, int x, int y);
	int  (*ui_dialog)(int window, const char* title, const char* text, const char* buttons);
	/* Start a program with an argument (usually a file for it to open);
	 * always a new instance. The program reads it with program_argument. */
	int  (*spawn_with)(const char* name_or_path, const char* argument);
	int  (*program_argument)(char* out, int max);

	/* ── Version 5: theme, clipboard, display ──────────────────────────── */
	/* 0 light, 1 dark. Changing it redraws every window; all windows get
	 * RITOS_EVENT_SETTINGS_CHANGED so programs can redraw what they draw. */
	int  (*theme_get)(void);
	void (*theme_set)(int dark);
	/* The system clipboard (text). get returns the full length. */
	int  (*clipboard_set)(const char* text, int length);
	int  (*clipboard_get)(char* out, int max);
	/* Screen sizes the display can show (scale 0), the current mode, and
	 * changing it (width/height 0: keep the size, change only the scale) */
	int  (*display_modes)(ritos_display_mode* out, int max);
	int  (*display_get)(ritos_display_mode* out);
	int  (*display_set)(int width, int height, int scale);

	/* ── Version 6: Open and Save dialogs ─────────────────────────────── */
	/* Shows the system file picker for one of the program's windows
	 * (mode RITOS_FILE_OPEN or RITOS_FILE_SAVE); folder and name are the
	 * starting folder and file name (may be null). Returns a request id;
	 * the answer arrives as UI_EVENT_FILE. */
	int  (*file_dialog)(int window, int mode, const char* title, const char* folder,
	                    const char* name);
	/* The chosen path, once UI_EVENT_FILE said one was chosen */
	int  (*file_dialog_result)(int id, char* out, int max);
	/* Used by the file picker itself to answer a request */
	int  (*file_dialog_reply)(int id, const char* path);

	/* ── v7: networking and devices ── */
	int  (*net_info)(ritos_net_info* out);
	/* Name ("example.com" or "10.0.2.2") to an IPv4 address; 0 on success */
	int  (*net_resolve)(const char* host, uint32_t* address);
	/* Open a TCP connection; a handle > 0, or -1 */
	int  (*net_connect)(uint32_t address, int port, int timeout_ms);
	/* Queue bytes to send; returns how many were taken (all, unless the
	 * connection broke) */
	int  (*net_send)(int handle, const void* data, int length);
	/* Bytes received (> 0), RITOS_NET_CLOSED, _ERROR or _TIMEOUT; a
	 * negative timeout waits for ever */
	int  (*net_receive)(int handle, void* out, int max, int timeout_ms);
	int  (*net_close)(int handle);
	/* Round trip time in ms, or -1 */
	int  (*net_ping)(uint32_t address, int timeout_ms);
	/* The hardware the system found: one "kind|name|detail" line per device */
	int  (*device_list)(char* out, int max);
};

/* System font faces (Inter and JetBrains Mono, baked at build time) */
#define RITOS_FONT_SMALL      0   /* Inter 13px: secondary text        */
#define RITOS_FONT_BODY       1   /* Inter 15px: default UI text       */
#define RITOS_FONT_BODY_BOLD  2   /* Inter SemiBold 15px: emphasis     */
#define RITOS_FONT_TITLE      3   /* Inter Medium 14px: title bars     */
#define RITOS_FONT_H2         4   /* Inter SemiBold 22px: headings     */
#define RITOS_FONT_H1         5   /* Inter Display SemiBold 40px       */
#define RITOS_FONT_MONO       6   /* JetBrains Mono 14px: code, terminals */
#define RITOS_FONT_SUBTITLE   7   /* Inter SemiBold 18px               */
#define RITOS_FONT_DISPLAY    8   /* Inter Display 54px: big numbers   */
#define RITOS_FONT_CAPTION    9   /* Inter 12px                        */

#ifdef __cplusplus
}
#endif

#endif
