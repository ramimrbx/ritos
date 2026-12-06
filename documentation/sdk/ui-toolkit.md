# The RitOS UI toolkit

The UI toolkit is part of the system. A program creates a window and
controls; the system draws them in the RitOS style (light theme, Inter
text, rounded corners, accent blue), handles hovering, pressing, focus,
the text cursor, scrolling and the keyboard, and tells the program what
happened. Every program therefore looks and behaves alike, and none of them
needs access to the screen.

All functions are in `<ritos.h>`; the constants are in `<ritos_api.h>`.

## Windows

```c
int ui_window(const char* title, int width, int height, uint32_t flags);
```

Creates an application window whose **client area** (the part below the
title bar) is `width` × `height` pixels, and returns its id (negative on
failure). The system adds the title bar with the program's icon and title,
the minimize/maximize/close buttons, a shadow, and a taskbar button. New
windows open cascaded from the top left.

Flags:

| Flag | Effect |
|---|---|
| `UI_WINDOW_RESIZABLE` | edges and corners can be dragged; maximize is offered |
| `UI_WINDOW_NO_MAXIMIZE` | no maximize button (automatic without RESIZABLE) |
| `UI_WINDOW_HIDDEN` | created hidden; show it with `ui_window_state(win, RITOS_WINDOW_SHOW)` |

The title is control 0: `ui_set_text(win, 0, "Report.txt - Writer")`.

Other window actions: `ui_window_state(win, action)` with
`RITOS_WINDOW_SHOW`, `HIDE`, `MINIMIZE`, `MAXIMIZE`, `RESTORE`, `ACTIVATE`;
`ui_close_window(win)`.

The user can always move a window by its title bar, double-click it to
maximize, right-click it for the window menu, and use the caption buttons;
the program only hears about it through `RITOS_EVENT_RESIZE` (new client
size in `x`, `y`; `key` is 1 when maximized).

## Controls

```c
int ui_create(int win, int type, int x, int y, int width, int height, const char* text);
```

or the shortcuts below. Coordinates are in the client area. The return value
is the control id (positive), used in every other call and in events.

| Function | Control | `text` means |
|---|---|---|
| `ui_label` | text, one or more lines | the text |
| `ui_button` | push button | the caption |
| `ui_textbox` | one line of editable text | placeholder shown while empty |
| `ui_textarea` | many lines, scrolls | placeholder |
| `ui_list` | rows with an icon, text and a right-hand detail | – |
| `ui_progress` | progress bar, `value` 0..`max` (default 100) | – |
| `ui_toggle` | on/off switch with a label | the label |
| `ui_image` | ARGB picture, scaled to fit; clickable | – |
| `ui_canvas` | a surface the program draws into | – |
| `ui_card` | rounded panel to group controls (draw it first) | – |
| `ui_separator` | thin line (horizontal or vertical by shape) | – |

Controls are drawn in the order they were created, so create cards and
backgrounds before the controls on top of them. A window holds up to 192
controls. `ui_destroy(win, id)` removes one.

### Text and values

| Call | Use |
|---|---|
| `ui_set_text(win, id, text)` | label text, button caption, text box contents, toggle label |
| `ui_append_text(win, id, text)` | add to the end (logs, terminals; a text area follows the end) |
| `ui_get_text(win, id, buffer, size)` | read back (returns the length) |
| `ui_value(win, id)` / `ui_set_value(win, id, v)` | progress, toggle (0/1), list selection (-1 = none), image tile selected (0/1) |

Text is UTF-8. Latin text, common symbols (← → ↑ ↓ × ÷ − • … ✓ √ €) and
Bengali are supported. A text box holds up to 1 KB, a text area 512 KB.

### Lists

```c
int list = ui_list(win, 0, 0, 300, 400);
ui_list_add(win, list, "Report.txt", "12 KB", UI_ICON_DOCUMENT);
ui_list_add(win, list, "Photos", "Folder", UI_ICON_FOLDER);
ui_list_clear(win, list);
```

Icons: `UI_ICON_NONE`, `FOLDER`, `FILE`, `DOCUMENT`, `IMAGE`, `APP`, `DISK`,
`HOME`, `DESKTOP`, `SETTINGS`, `INFO`, `PALETTE`, `SYSTEM`, `TRASH`,
`NETWORK`, `USB`. Clicking or the
arrow keys select a row (`UI_EVENT_CHANGE`, `y` = row); a double-click or Enter
sends `UI_EVENT_SUBMIT`. The mouse wheel and the scroll bar scroll. With
`UI_STYLE_NAV` a list looks like a navigation pane (settings pages, places).

### Pictures

```c
uint32_t* pixels = ...;                    /* w*h ARGB, row after row */
ui_set_image(win, image, pixels, w, h);    /* the system keeps a copy */
```

The picture is scaled to fit the control (`UI_STYLE_COVER`: fill and crop).
An image control sends `UI_EVENT_CLICK`; with `ui_set_value(win, id, 1)` it
shows a selection ring and with `UI_STYLE_SUBTLE` a hover ring, so images
work as picker tiles (Settings uses this for wallpapers).

## Properties

`ui_set(win, id, property, value)` and `ui_get(win, id, property)`:

| Property | Meaning |
|---|---|
| `UI_PROP_VALUE` | see above |
| `UI_PROP_STYLE` | style flags (below); also `ui_style(win, id, flags)` |
| `UI_PROP_ANCHOR` | anchors (below); also `ui_anchor(win, id, flags)` |
| `UI_PROP_VISIBLE` | 0 hides; also `ui_show(win, id, 0/1)` |
| `UI_PROP_ENABLED` | 0 greys out and ignores input; also `ui_enable` |
| `UI_PROP_FOCUS` | set 1: give keyboard focus (`ui_focus`); get: has it |
| `UI_PROP_X`, `Y`, `WIDTH`, `HEIGHT` | position and size; also `ui_move` |
| `UI_PROP_MAX` | progress maximum |
| `UI_PROP_COUNT` | get: list rows, or text length |
| `UI_PROP_CLEAR` | set: remove all rows / all text |
| `UI_PROP_SCROLL` | first visible row or line |
| `UI_PROP_COLOR` | ARGB: label text colour, button face, card or canvas background |
| `UI_PROP_CARET` | text cursor position (bytes) |

## Styles

A style is one **text role** plus any number of flags.

Text roles (labels, buttons, text boxes): `UI_TEXT_BODY` (15 px, default),
`UI_TEXT_CAPTION` (12 px), `UI_TEXT_SMALL` (13 px), `UI_TEXT_STRONG` (15 px
semibold), `UI_TEXT_SUBTITLE` (18 px semibold), `UI_TEXT_TITLE` (22 px
semibold), `UI_TEXT_DISPLAY` (54 px, big numbers), `UI_TEXT_MONO` (JetBrains
Mono 14 px).

Flags:

| Flag | For | Effect |
|---|---|---|
| `UI_TEXT_SECONDARY` | labels | grey text |
| `UI_TEXT_ACCENT` | labels | accent-coloured text |
| `UI_ALIGN_CENTER`, `UI_ALIGN_RIGHT` | labels | alignment |
| `UI_TEXT_WRAP` | labels | wrap long lines at spaces |
| `UI_STYLE_ACCENT` | buttons | filled accent button (the main action) |
| `UI_STYLE_SUBTLE` | buttons, images | no face until hovered (toolbars, tabs) |
| `UI_STYLE_DANGER` | buttons | red (destructive actions) |
| `UI_STYLE_ALT` | buttons | the darker secondary face (calculator operators) |
| `UI_STYLE_NAV` | lists | navigation pane look |
| `UI_STYLE_READ_ONLY` | text boxes/areas | selectable, not editable |
| `UI_STYLE_DARK` | text boxes/areas | dark terminal look |
| `UI_STYLE_COVER` | images | fill and crop |

```c
ui_style(win, title, UI_TEXT_TITLE);
ui_style(win, save, UI_STYLE_ACCENT);
ui_style(win, hint, UI_TEXT_CAPTION | UI_TEXT_SECONDARY | UI_TEXT_WRAP);
```

## Layout and resizing

Each control keeps fixed distances to the window edges it is **anchored**
to. The default is `UI_ANCHOR_LEFT | UI_ANCHOR_TOP` (it stays where it is).

| Anchors (combined with `|`) | When the window grows |
|---|---|
| `LEFT + TOP` | stays put |
| `RIGHT + TOP` | moves right with the edge |
| `LEFT + RIGHT + TOP` | gets wider |
| `LEFT + BOTTOM` | moves down |
| `UI_ANCHOR_ALL` | grows in both directions (the main content) |

Design the window at its starting size, then anchor:

```c
int text = ui_textarea(win, 12, 52, W - 24, H - 64, "");
ui_anchor(win, text, UI_ANCHOR_ALL);
int save = ui_button(win, W - 92, 10, 80, 32, "Save");
ui_anchor(win, save, UI_ANCHOR_RIGHT | UI_ANCHOR_TOP);
```

Recommended spacing: 12–24 px margins, 32–36 px tall buttons and text
boxes, 8 px between related controls, cards for groups.

## Keyboard, selection and the clipboard

Tab moves the focus between buttons, text boxes, lists and toggles (a focus
ring shows). Space or Enter presses the focused button. Text boxes handle
typing, Backspace, Delete, arrows, Home and End; text areas also Up, Down,
Page Up/Down and Tab. Shift with the arrows, Home or End selects text, as
does dragging with the mouse; Ctrl+A selects everything, Ctrl+C copies,
Ctrl+X cuts and Ctrl+V pastes through the system clipboard. Read-only text
can be selected and copied too. Keys that no control uses (and Ctrl+letter
combinations, `RITOS_KEY_CTRL('s')`) arrive as `RITOS_EVENT_KEY`.

## Light and dark

The toolkit draws in the system theme, light or dark, and switches every
window the moment the user changes it. Don't give controls fixed colours
that only suit one theme; when a program paints a canvas, pick its colours
with `rt_dark_mode()` and repaint on `RITOS_EVENT_SETTINGS_CHANGED`.

## Menus

```c
ritos_menu_item items[] = {
    { "Open",   1, 0 },
    { "Rename", 2, 0 },
    { 0,        0, UI_MENU_SEPARATOR },
    { "Delete", 3, can_delete ? 0 : UI_MENU_DISABLED },
};
ui_menu(win, items, 4, -1, -1);            /* -1, -1: at the pointer */
...
if (e.type == UI_EVENT_MENU && e.x == 3) delete_it();
```

`UI_MENU_CHECKED` puts a check mark on an item. A menu closes when an item
is chosen, on Escape, or on a click elsewhere (then no event arrives).

Right-clicking a control sends `UI_EVENT_CONTEXT` (`x` = control; for a list
`y` = the row under the pointer, which is selected first) – the place to
open a context menu.

## Message boxes

```c
int asking = ui_dialog(win, "Delete", "Delete Report.txt?", "Delete|Cancel");
...
if (e.type == UI_EVENT_DIALOG && e.y == asking && e.x == 0) delete_it();
```

Buttons are separated by `|` (up to four); the first is the accented
default. The answer is `UI_EVENT_DIALOG` with `x` = button index (-1 when the
box was closed or Escape was pressed) and `y` = the id `ui_dialog` returned.
The box does not block the program.

For choosing a file use the system Open and Save dialogs, `ui_open_dialog`
and `ui_save_dialog` (see the API reference); the answer arrives as
`UI_EVENT_FILE`.

## Canvases: drawing your own graphics

A canvas is a control whose pixels the program draws. Drawing happens
between `ui_canvas_begin` and `ui_canvas_end`, in the canvas's own
coordinates; the system shows the result when `ui_canvas_end` is called.

```c
int c = ui_canvas(win, 12, 12, 400, 300);
ui_canvas_begin(win, c);
gfx_clear(0xFFFFFFFF);
gfx_round_rect(20, 20, 120, 60, 8, 0xFF0067C0);
gfx_text("Score: 10", 30, 40, RITOS_FONT_BODY_BOLD, 0xFFFFFFFF);
gfx_line(0, 299, 399, 0, 2, 0x80000000);
ui_canvas_end(win, c);
```

Drawing functions: `gfx_clear`, `gfx_rect` (blended), `gfx_round_rect`,
`gfx_round_outline`, `gfx_circle`, `gfx_line` (anti-aliased, any
thickness), `gfx_gradient_v`, `gfx_gradient_h`, `gfx_image`,
`gfx_image_scaled`, `gfx_text`, `gfx_text_width`, `gfx_font_height`.
Colours are `0xAARRGGBB`; alpha blends. Fonts are `RITOS_FONT_SMALL`,
`BODY`, `BODY_BOLD`, `TITLE`, `SUBTITLE`, `H2`, `H1`, `DISPLAY`, `MONO`,
`CAPTION`.

The canvas keeps its pixels between frames. When it is resized (anchors) the
old content stays in the top-left corner and the new area is transparent;
redraw on `RITOS_EVENT_RESIZE`.

Pointer events over a canvas: `UI_EVENT_POINTER_DOWN`, `UI_EVENT_POINTER_MOVE`
and `UI_EVENT_POINTER_UP`, with `key` = the canvas id, `x`/`y` inside the
canvas and `buttons` (bit 0 left, bit 1 right, bit 2 middle). While a button
is held the canvas keeps receiving moves even outside it. Moves are combined
when the program is slower than the mouse. Mouse-wheel turns over anything
that does not scroll arrive as `RITOS_EVENT_MOUSE_WHEEL` (`key` = notches,
positive = down).

See `sdk/examples/sketch` for a complete drawing program, and
`userspace/applications/clock` and `system_monitor` for canvases updated on
a timer.
