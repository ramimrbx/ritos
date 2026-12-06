# RitOS API reference

Everything a program can do, as declared in `sdk/include/ritos.h` (friendly
functions) and `sdk/include/ritos_api.h` (the system interface table and
constants). API version: **7**.

Return values: functions returning `int` give 1 (or a count, an id) on
success and 0 or a negative number on failure, unless stated otherwise.

* [Program](#program) · [Memory and text](#memory-and-text) ·
  [Files](#files) · [Windows and controls](#windows-and-controls) ·
  [Drawing](#drawing) · [Events](#events) · [Keys](#keys) ·
  [System information](#system-information) · [Wallpapers](#wallpapers) ·
  [Theme, clipboard and display](#theme-clipboard-and-display) ·
  [The interface table](#the-interface-table)

## Program

| Function | Description |
|---|---|
| `int main(void)` | written by you; its return value is the exit code |
| `void rt_exit(int code)` | end the program now (windows close) |
| `void rt_yield(void)` | give the processor to others for a moment |
| `uint32_t rt_uptime_ms(void)` | milliseconds since the system started |
| `void rt_sleep_ms(uint32_t ms)` | sleep (prefer `ui_wait` with a timeout in windowed programs) |
| `int rt_launch(const char* name_or_path)` | start a program: a system app name (`"Calculator"`, `"Text Editor"`, `"File Manager"`, `"Settings"`, `"Terminal"`, `"Clock"`, `"Calendar"`, `"System Monitor"`, `"Image Viewer"`) or a path to an `.rbx`. A running system app is brought to the front instead. Returns the process id or -1 |
| `int rt_open_with(const char* program, const char* argument)` | start a new instance with an argument (usually a file path, up to 255 bytes) |
| `int rt_argument(char* out, int max)` | the argument this program was started with; returns its length (0 = none) |
| `void rt_time(int* hour, int* minute, int* second)` | local time |
| `void rt_date(int* year, int* month, int* day)` | date (four-digit year, month 1–12) |
| `int rt_processes(ritos_process_info* out, int max)` | running programs (see [structures](#structures)) |
| `int rt_end_process(int pid)` | end a program (not the desktop) |
| `void rt_reboot(void)`, `void rt_shutdown(void)` | restart or power off the computer |

## Memory and text

| Function | Description |
|---|---|
| `void* malloc(size_t)`, `calloc`, `realloc`, `void free(void*)` | the program's heap (up to 768 MB address space, limited by RAM). New memory is zeroed |
| `size_t rt_heap_in_use(void)` | bytes currently allocated |
| `memset`, `memcpy`, `memmove`, `memcmp` | as in C |
| `strlen`, `strcmp`, `strncmp`, `strcpy`, `strncpy`, `strcat`, `strchr`, `strrchr`, `strstr`, `strdup` | as in C (`strdup` uses `malloc`) |
| `size_t rt_copy(char* dst, const char* src, size_t size)` | copy that always ends the text; returns `strlen(src)` |
| `int rt_atoi(const char* s)` | decimal text to number |
| `int rt_format(char* out, int size, const char* format, ...)` | printf-style: `%d %i %u %x %X %c %s %p %%`, flags `-` and `0`, a width, `%.Nf` for doubles (N ≤ 6), `%.Ns` to cut strings. Always ends the text; returns the full length |

## Files

The file system keeps whole files in memory; names are absolute paths up to
127 bytes, files up to 8 MB.

| Function | Description |
|---|---|
| `int rt_file_exists(const char* path)` | 1 if the file exists |
| `int rt_file_size(const char* path)` | size in bytes, -1 if missing |
| `int rt_file_read(const char* path, char* buf, int max)` | copies up to `max` bytes (plus a terminating 0 if there is room); returns the file's full size or -1 |
| `char* rt_file_load(const char* path, int* length)` | whole file in a new buffer ending in 0; `free` it. 0 if missing |
| `int rt_file_write(const char* path, const char* data, int length)` | create or replace |
| `int rt_file_delete(const char* path)` | delete |
| `int rt_file_rename(const char* from, const char* to)` | rename or move |
| `int rt_file_list(const char* prefix, char* names, int name_size, int max)` | paths starting with `prefix` (e.g. a folder `"/apps/"`), each written into a `name_size`-byte slot of `names`; returns how many |

Disk (FAT16/FAT32) through the interface table: `ritos->storage_describe(out, max)`
(drive and file-system description), `ritos->storage_import()` (copies the
disk's files to `/volumes/disk/`, returns the count or -1),
`ritos->storage_export(path)` (writes a file to the disk under its base name),
`ritos->storage_delete(name)`, `ritos->storage_rename(from, to)`.

## Windows and controls

See the [UI toolkit guide](ui-toolkit.md) for explanations and examples.

| Function | Description |
|---|---|
| `int ui_window(title, width, height, flags)` | application window (client size), `UI_WINDOW_RESIZABLE`, `UI_WINDOW_NO_MAXIMIZE`, `UI_WINDOW_HIDDEN` |
| `int ui_create(win, type, x, y, w, h, text)` | any control type |
| `ui_label`, `ui_button`, `ui_textbox`, `ui_textarea`, `ui_list`, `ui_progress`, `ui_toggle`, `ui_image`, `ui_canvas`, `ui_card`, `ui_separator` | `(win, x, y, w, h[, text])` |
| `void ui_destroy(win, id)` | remove a control |
| `int ui_set(win, id, property, value)`, `int ui_get(win, id, property)` | properties `UI_PROP_*` |
| `ui_style`, `ui_anchor`, `ui_show`, `ui_enable`, `ui_focus`, `ui_value`, `ui_set_value`, `ui_move` | property shortcuts |
| `int ui_set_text(win, id, text)` | id 0 = window title |
| `int ui_append_text(win, id, text)` | add to the end |
| `int ui_get_text(win, id, out, max)` | returns the length copied |
| `int ui_list_add(win, list, text, detail, icon)` | returns the row index |
| `int ui_list_clear(win, list)` | remove all rows |
| `int ui_set_image(win, id, argb, w, h)` | picture (copied; up to 4096×4096); `argb` 0 clears |
| `int ui_canvas_begin(win, id)`, `void ui_canvas_end(win, id)` | draw into a canvas |
| `int ui_menu(win, items, count, x, y)` | pop-up menu (x or y < 0: at the pointer) |
| `int ui_dialog(win, title, text, buttons)` | message box, returns its id |
| `void ui_window_state(win, action)` | `RITOS_WINDOW_SHOW`, `HIDE`, `MINIMIZE`, `MAXIMIZE`, `RESTORE`, `ACTIVATE` |
| `void ui_close_window(win)` | close a window (the program keeps running) |
| `int ui_wait(ritos_event* e, uint32_t timeout_ms)` | next event; 0 on timeout (0 = wait forever) |

Control types: `UI_LABEL 1`, `UI_BUTTON 2`, `UI_TEXTBOX 3`, `UI_TEXTAREA 4`,
`UI_LIST 5`, `UI_PROGRESS 6`, `UI_TOGGLE 7`, `UI_IMAGE 8`, `UI_CANVAS 9`,
`UI_CARD 10`, `UI_SEPARATOR 11`.

Properties: `UI_PROP_VALUE 1`, `STYLE 2`, `ANCHOR 3`, `VISIBLE 4`,
`ENABLED 5`, `FOCUS 6`, `X 7`, `Y 8`, `WIDTH 9`, `HEIGHT 10`, `MAX 11`,
`COUNT 12`, `CLEAR 13`, `SCROLL 14`, `COLOR 15`, `CARET 16`.

## Drawing

Only inside `ui_canvas_begin`/`ui_canvas_end`; coordinates are relative to
the canvas. Colours are `0xAARRGGBB`.

| Function | Description |
|---|---|
| `gfx_clear(argb)` | fill the whole canvas, alpha included (0 = transparent) |
| `gfx_rect(x, y, w, h, argb)` | rectangle, blended |
| `gfx_round_rect(x, y, w, h, r, argb)` | rounded rectangle, anti-aliased |
| `gfx_round_outline(x, y, w, h, r, argb)` | 1 px rounded outline |
| `gfx_circle(cx, cy, r, argb)` | filled circle |
| `gfx_line(x0, y0, x1, y1, thickness, argb)` | anti-aliased line |
| `gfx_gradient_v(x, y, w, h, top, bottom)`, `gfx_gradient_h(...)` | gradients |
| `gfx_image(argb, x, y, w, h)` | blended picture |
| `gfx_image_scaled(argb, sw, sh, x, y, w, h)` | scaled (bilinear) |
| `gfx_text(text, x, y, font, argb)` | UTF-8 text; `x, y` is the top-left of the line |
| `int gfx_text_width(text, font)`, `int gfx_font_height(font)` | measuring |

Fonts: `RITOS_FONT_SMALL 0` (Inter 13), `BODY 1` (Inter 15), `BODY_BOLD 2`
(Inter SemiBold 15), `TITLE 3` (Inter Medium 14), `H2 4` (Inter SemiBold
22), `H1 5` (Inter Display SemiBold 40), `MONO 6` (JetBrains Mono 14),
`SUBTITLE 7` (Inter SemiBold 18), `DISPLAY 8` (Inter Display 54),
`CAPTION 9` (Inter 12).

## Events

```c
typedef struct ritos_event {
    uint32_t type;
    int      window;     /* which of the program's windows */
    int      x, y;
    uint32_t buttons;
    uint32_t key;
    uint32_t time_ms;    /* uptime when it happened */
} ritos_event;
```

| Type | Value | Fields |
|---|---|---|
| `RITOS_EVENT_KEY` | 5 | `key`: a key no control used |
| `RITOS_EVENT_FOCUS` / `BLUR` | 6 / 7 | the window got / lost the keyboard |
| `RITOS_EVENT_RESIZE` | 8 | `x`, `y`: client size; `key` 1 if maximized |
| `RITOS_EVENT_CLOSE` | 9 | close button, window menu, or taskbar *Close* |
| `RITOS_EVENT_MOUSE_WHEEL` | 12 | `x`, `y` client position, `key` notches (signed, + = down) |
| `RITOS_EVENT_SETTINGS_CHANGED` | 13 | the theme, the screen size or the wallpaper changed |
| `UI_EVENT_CLICK` | 32 | `x` control |
| `UI_EVENT_CHANGE` | 33 | `x` control, `y` value (text controls: new length) |
| `UI_EVENT_SUBMIT` | 34 | `x` control, `y` value |
| `UI_EVENT_POINTER_DOWN` / `MOVE` / `UP` | 35 / 36 / 37 | canvas: `key` control, `x`, `y` inside it, `buttons` |
| `UI_EVENT_MENU` | 38 | `x` item id |
| `UI_EVENT_DIALOG` | 39 | `x` button index (-1 closed), `y` dialog id |
| `UI_EVENT_CONTEXT` | 40 | right click: `x` control, `y` list row or -1 |

Programs that draw raw windows (see [the interface table](#the-interface-table))
also get `RITOS_EVENT_MOUSE_MOVE 1`, `MOUSE_DOWN 2`, `MOUSE_UP 3`,
`MOUSE_LEAVE 4`; the desktop gets `WINDOWS_CHANGED 10` and `DISMISS 11`.

## Keys

Printable keys arrive as their ASCII code. Others:

| Key | Code |
|---|---|
| `RITOS_KEY_BACKSPACE` | `'\b'` |
| `RITOS_KEY_TAB` | `'\t'` |
| `RITOS_KEY_ENTER` | `'\n'` |
| `RITOS_KEY_ESCAPE` | 27 |
| `RITOS_KEY_LEFT`, `RIGHT`, `UP`, `DOWN` | 0x1C, 0x1D, 0x1E, 0x1F |
| `RITOS_KEY_HOME`, `END` | 0x0E, 0x0F |
| `RITOS_KEY_PAGE_UP`, `PAGE_DOWN` | 0x10, 0x11 |
| `RITOS_KEY_DELETE` | 0x7F |
| `RITOS_KEY_CTRL('a')` … `RITOS_KEY_CTRL('z')` | 0x81 … 0x9A |
| `RITOS_KEY_SUPER` | 0x12 (the Windows key; the desktop uses it for the start menu) |
| `RITOS_KEY_SHIFT` | flag 0x1000, added to arrows, Home, End, Page Up/Down while Shift is held |

Text boxes and text areas handle Ctrl+A (select all), Ctrl+C, Ctrl+X and
Ctrl+V themselves; other Ctrl combinations reach the program.

## System information

```c
typedef struct ritos_sysinfo {
    uint32_t memory_total, memory_free;   /* bytes */
    uint32_t cpu_load_permille;           /* 0..1000 over the last second */
    uint32_t uptime_ms;
    int      processes;
    int      screen_width, screen_height;
    char     version[16];                 /* "0.8.0" */
} ritos_sysinfo;
int rt_sysinfo(ritos_sysinfo* out);
```

### Structures

```c
typedef struct ritos_process_info {
    int      pid;
    char     name[32];      /* file name of the .rbx */
    uint32_t memory_kb;     /* private memory in use */
    int      windows;       /* open windows */
} ritos_process_info;

typedef struct ritos_menu_item {
    const char* text;       /* 0 for a separator */
    int         id;         /* reported in UI_EVENT_MENU */
    uint32_t    flags;      /* UI_MENU_DISABLED, UI_MENU_SEPARATOR, UI_MENU_CHECKED */
} ritos_menu_item;
```

## Wallpapers

| Function | Description |
|---|---|
| `int rt_wallpaper_count(void)` | built-in wallpapers |
| `int rt_wallpaper(void)` | the current one |
| `void rt_set_wallpaper(int index)` | change it now (the desktop redraws) |
| `int rt_wallpaper_preview(int index, uint32_t* out, int w, int h)` | scaled preview into `out` (w×h ARGB) |

To keep the choice after a restart, write `wallpaper=N` to
`/users/<user>/configuration/appearance.txt`, as Settings does.

## Theme, clipboard and display

| Function | Description |
|---|---|
| `int rt_dark_mode(void)` | 1 in dark mode |
| `void rt_set_dark_mode(int dark)` | switch the whole system (also in Settings and Quick settings) |
| `int rt_clipboard_set(const char* text, int length)` | put text on the clipboard |
| `int rt_clipboard_get(char* out, int max)` | copy it out (ends in 0); returns its full length |
| `int rt_display_modes(ritos_display_mode* out, int max)` | screen sizes the display offers |
| `int rt_display(ritos_display_mode* out)` | the current size and scale |
| `int rt_set_display(int width, int height, int scale)` | change them; scale is 100, 125, 150, 175 or 200 percent |

When the theme or the screen changes every window gets
`RITOS_EVENT_SETTINGS_CHANGED`. The toolkit redraws controls by itself;
programs redraw what they paint in canvases, choosing colours with
`rt_dark_mode()`. After a screen change windows are moved to fit the new
size (resizable ones shrink if needed and get `RITOS_EVENT_RESIZE`).

```c
typedef struct ritos_display_mode {
    int width, height;     /* the physical screen */
    int scale;             /* percent; programs see width*100/scale x height*100/scale */
} ritos_display_mode;
```

## Open and Save dialogs

| Function | Description |
|---|---|
| `int ui_open_dialog(int win, const char* title, const char* folder)` | ask the user for a file to open |
| `int ui_save_dialog(int win, const char* title, const char* folder, const char* name)` | ask where to save; `name` is the suggested file name |
| `int rt_file_dialog_result(int id, char* out, int max)` | read the chosen path (up to `RITOS_PATH_MAX` bytes) |

Both return an id at once (or -1) and do not block. The system shows its own
picker, the same one every app uses: places, folders, a file name box and
New folder; Save asks before replacing a file. When the user is done the
window gets `UI_EVENT_FILE` with `x` = the id and `y` = 1 when a file was
chosen (0 when the user cancelled). Then `rt_file_dialog_result` gives the
full path:

```c
int saving = ui_save_dialog(win, "Save As", "/users/ramim/documents/", "Untitled.txt");
...
if (e.type == UI_EVENT_FILE && e.x == saving && e.y) {
    char path[RITOS_PATH_MAX];
    if (rt_file_dialog_result(saving, path, sizeof(path)) > 0) write_to(path);
}
```

The usual pattern: Save writes to the file the document came from and only
shows the dialog for a new document; Save As always shows it.

## Network (API v7)

| Function | Description |
|---|---|
| `int rt_net_info(ritos_net_info* out)` | card, link, address, gateway, DNS |
| `int rt_resolve(const char* host, uint32_t* address)` | name or `a.b.c.d` to an address; 0 on success |
| `int rt_connect(uint32_t address, int port, int timeout_ms)` | open a TCP connection: a handle > 0, or -1 |
| `int rt_send(int handle, const void* data, int length)` | send; returns the bytes taken |
| `int rt_receive(int handle, void* out, int max, int timeout_ms)` | bytes, `RITOS_NET_CLOSED` (0), `RITOS_NET_ERROR` or `RITOS_NET_TIMEOUT`; a negative timeout waits for ever |
| `int rt_close(int handle)` | finish the connection |
| `int rt_ping(uint32_t address, int timeout_ms)` | round trip in ms, or -1 |
| `void rt_ip_text(uint32_t address, char* out, int max)` | `"a.b.c.d"` |
| `int rt_devices(char* out, int max)` | the hardware found: `kind|name|detail` lines |

Addresses are IPv4 in network order (the bytes `a, b, c, d` in memory).
Connections close by themselves when the program ends. A minimal HTTP
request:

```c
uint32_t ip;
if (rt_resolve("example.com", &ip) == 0) {
    int c = rt_connect(ip, 80, 10000);
    const char* q = "GET / HTTP/1.0\r\nHost: example.com\r\n\r\n";
    rt_send(c, q, strlen(q));
    char buffer[4096];
    int n;
    while ((n = rt_receive(c, buffer, sizeof(buffer), 10000)) > 0) use(buffer, n);
    rt_close(c);
}
```

```c
typedef struct ritos_net_info {
    int present, link, configured, wireless;
    uint8_t mac[6], reserved[2];
    uint32_t address, netmask, gateway, dns;
    char adapter[48];
    uint32_t sent, received;
} ritos_net_info;
```

To open a page for the user, start the default browser with it:
`rt_open_with("Browser", "http://example.com/")`.

## The interface table

`<ritos.h>` is a thin layer over `const struct RitOS_API* ritos`, the table
the runtime builds before `main`. Every field is one system call whose
number is the field's position in the table; new fields are only ever added
at the end, so programs built for an older version keep working
(`ritos->version` tells which version the system has).

Lower-level calls in the table that `<ritos.h>` does not wrap:

* **Raw windows** (version 3): `window_create(spec)` with a
  `ritos_window_spec` (position, size, layer, flags, title),
  `window_begin_paint(id, ox, oy)` then the `fb_*` drawing calls,
  `window_present(id, x, y, w, h)`, `window_info`, `window_set_state`,
  `window_set_title`, `window_move`, `window_list`, `window_destroy`. The
  program then draws everything itself, title bar included, and handles raw
  mouse events. The desktop shell uses these; applications should use the
  toolkit.
* **Drawing** (`fb_fill_rect`, `fb_fill_rect_blend`, `fb_blit_argb`,
  `fb_fill_grad_v/h`, `fb_fill_rounded_rect`, `fb_fill_circle`,
  `fb_draw_text`, `fb_text_width`, `fb_font_height`,
  `fb_stroke_rounded_rect`, `fb_shadow_rounded_rect`, `fb_draw_line`,
  `fb_clear`, `fb_blit_argb_scaled`, `fb_draw_wallpaper`) – draw into the
  window or canvas chosen with `window_begin_paint` / `ui_canvas_begin`;
  without one they do nothing.
* **System**: `uptime_ms`, `sleep_ms`, `memory_total`, `memory_free`,
  `cpu_load_permille`, `process_count`, `spawn`, `spawn_with`,
  `program_argument`, `exit_program`, `shutdown`, `reboot`.

Calls that would give a program direct access to kernel memory or hardware
(the old `kmalloc`, `get_screen_buffer`, text-mode drawing, polling the
mouse and keyboard) are not served to programs: `kmalloc`/`kfree` and
`vfs_read_file`/`vfs_get_file_list` are provided by the runtime inside the
program instead, on the program's own heap.
