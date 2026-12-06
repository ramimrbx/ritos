// SPDX-License-Identifier: GPL-2.0-only
#include <ritos/window.hpp>
#include <rit/user_profile.h>
#include <ritos/fluent.hpp>
#include <rit/system.hpp>
#include <rit/rbx_module.h>
#include <rit/rbx_format.h>
#include <ritos/context_menu.hpp>
#include <stdint.h>
#include <stddef.h>

/*
 * The desktop shell: a standalone program like every app.
 *
 * It owns three windows of its own:
 *   - the background (wallpaper and desktop icons), below everything,
 *   - the taskbar panel, always above application windows,
 *   - the start menu, a popup shown on demand.
 * Application windows belong to their own programs; the desktop only
 * lists them in the taskbar and asks the system to start, focus or
 * minimize them. If the desktop ever stops, the open apps keep running
 * and the system starts it again.
 */

extern const RitOS_API* g_api;
extern "C" void* memset(void* buffer, int value, size_t size);

/* Fallback desktop colour when no wallpaper is available / solid mode */
#define C_DESK_SOLID 0xFF0F6CBDu
#define C_LABEL      0xFFFFFFFFu
#define C_LABEL_SH   0x90000000u

/* ── Desktop icon grid (large icons down the left edge) ────────────────── */
#define MAX_SHORTCUTS 16
#define SLOT_W   96
#define SLOT_H   90
#define GRID_X0  16
#define GRID_Y0  16
#define ICON_PX  48   /* embedded 64x64 icons drawn scaled to 48x48 */

struct Shortcut {
    char label[24];
    char target[64];
    char argument[96];      /* "arg=" line: what the program should open */
    const uint32_t* icon;   /* points at the icon inside the .rbx in VFS */
};
static Shortcut g_shortcuts[MAX_SHORTCUTS];
static int g_shortcut_count = 0;
static int g_icon_rows = 4;

static int slot_px(int idx) { return GRID_X0 + (idx / g_icon_rows) * SLOT_W; }
static int slot_py(int idx) { return GRID_Y0 + (idx % g_icon_rows) * SLOT_H; }

/* Read the embedded icon straight out of a .rbx file in the VFS */
static const uint32_t* rbx_icon(const char* path) {
    int len = 0;
    const char* data = g_api->vfs_read_file(path, &len);
    if (!data || len < (int)sizeof(rbx_header_t)) return nullptr;
    const rbx_header_t* h = (const rbx_header_t*)data;
    if (h->magic[0]!='R' || h->magic[1]!='B' || h->magic[2]!='X' || h->magic[3]!='2')
        return nullptr;
    if (h->icon_size != RBX_ICON_BYTES) return nullptr;
    if (h->icon_offset + h->icon_size > (uint32_t)len) return nullptr;
    return (const uint32_t*)(data + h->icon_offset);
}

/* Populate the desktop from the .stct shortcut files in the desktop folder */
static void load_shortcuts() {
    g_shortcut_count = 0;
    const char* files[64];
    int n = g_api->vfs_get_file_list(files, 64);
    for (int i = 0; i < n && g_shortcut_count < MAX_SHORTCUTS; i++) {
        const char* f = files[i];
        const char* pre = RITOS_HOME_DESKTOP;
        int p = 0; while (pre[p] && f[p] == pre[p]) p++;
        if (pre[p]) continue;
        int fl = 0; while (f[fl]) fl++;
        if (fl < 6 || f[fl-5]!='.' || f[fl-4]!='s' || f[fl-3]!='t' || f[fl-2]!='c' || f[fl-1]!='t')
            continue;

        Shortcut& sc = g_shortcuts[g_shortcut_count];
        int li = 0;
        for (int k = p; k < fl - 5 && li < 23; k++) sc.label[li++] = (f[k] == '_') ? ' ' : f[k];
        sc.label[li] = '\0';

        int clen = 0;
        const char* c = g_api->vfs_read_file(f, &clen);
        if (!c || clen <= 0) continue;
        int ti = 0;
        while (ti < clen && ti < 63 && c[ti] && c[ti] != '\n' && c[ti] != '\r') {
            sc.target[ti] = c[ti]; ti++;
        }
        sc.target[ti] = '\0';

        /* Further lines: "arg=<argument>" and "icon=<64x64 ARGB file>" */
        sc.argument[0] = '\0';
        const uint32_t* own_icon = nullptr;
        int at = ti;
        while (at < clen) {
            while (at < clen && (c[at] == '\n' || c[at] == '\r')) at++;
            int start = at;
            while (at < clen && c[at] != '\n' && c[at] != '\r') at++;
            int len = at - start;
            if (len > 4 && c[start] == 'a' && c[start+1] == 'r' && c[start+2] == 'g' && c[start+3] == '=') {
                int n = 0;
                for (int k = start + 4; k < at && n < 95; k++) sc.argument[n++] = c[k];
                sc.argument[n] = '\0';
            } else if (len > 5 && c[start] == 'i' && c[start+1] == 'c' && c[start+2] == 'o' &&
                       c[start+3] == 'n' && c[start+4] == '=') {
                char path[96];
                int n = 0;
                for (int k = start + 5; k < at && n < 95; k++) path[n++] = c[k];
                path[n] = '\0';
                int ilen = 0;
                const char* data = g_api->vfs_read_file(path, &ilen);
                if (data && ilen == (int)RBX_ICON_BYTES) own_icon = (const uint32_t*)data;
            }
        }

        sc.icon = own_icon ? own_icon : rbx_icon(sc.target);
        g_shortcut_count++;
    }
}

/* ── Shell state ──────────────────────────────────────────────────────── */

static int g_sw = 0, g_sh = 0;
static int g_background = -1, g_panel = -1, g_menu = -1;
static rbx_module* g_taskbar   = nullptr;
static rbx_module* g_startmenu = nullptr;

static bool     g_menu_open = false;

/* Quick settings ("control center") above the taskbar's right end */
static int      g_cc = -1;
static bool     g_cc_open = false;
static uint32_t g_cc_dismissed_at = 0;
#define CC_W 360
#define CC_H 268
static uint32_t g_menu_dismissed_at = 0;   /* ms; see set_menu() */

static int g_mouse_x = -1, g_mouse_y = -1; /* screen coordinates */
static int g_hover_icon = -1;
static int g_last_minute = -1;
static int g_last_appearance = -2;

/* Right-click menus */
static ritos::ContextMenu g_context;
enum {
    CTX_TERMINAL = 1, CTX_FILES, CTX_MONITOR, CTX_PERSONALIZE, CTX_REFRESH,
    CTX_TASK_RESTORE, CTX_TASK_MINIMIZE, CTX_TASK_CLOSE, CTX_SHOW_DESKTOP,
};
static int g_context_task = -1;        /* window id the taskbar menu is for */

/* Taskbar tooltips: shown after the pointer rests on a button */
#define TIP_DELAY_MS 500
#define TIP_NONE   -1
#define TIP_START  -2
#define TIP_CLOCK  -3
static int      g_tip_item = TIP_NONE; /* task index, TIP_START, TIP_CLOCK */
static uint32_t g_tip_due = 0;         /* 0 = nothing pending             */
static int      g_tip_window = -1;

/* Application windows, for the taskbar (oldest first) */
#define MAX_TASKS 32
static ritos_window_entry g_tasks[MAX_TASKS];
static const uint32_t*    g_task_icons[MAX_TASKS];
static int                g_task_count = 0;

/* Start-menu panel geometry. The start_menu module computes the exact same
 * values from the framebuffer size; keep the two in sync. */
static int sm_w() { return 560; }
static int sm_h() {
    int h = 620;
    int avail = g_sh - fluent::TASKBAR_H - 16;
    return h > avail ? avail : h;
}
static int sm_x() { return 8; }
static int sm_y() { return g_sh - fluent::TASKBAR_H - 8 - sm_h(); }

static int panel_y() { return g_sh - fluent::TASKBAR_H; }

static void refresh_tasks() {
    static ritos_window_entry all[64];
    int n = g_api->window_list(all, 64);
    g_task_count = 0;
    for (int i = 0; i < n && g_task_count < MAX_TASKS; i++) {
        if (all[i].layer != RITOS_LAYER_NORMAL) continue;
        g_tasks[g_task_count] = all[i];
        g_task_icons[g_task_count] = rbx_icon(all[i].program);
        g_task_count++;
    }
}

/* Clear a window surface to transparent before painting it again */
static void clear_window(int id) {
    g_api->window_begin_paint(id, 0, 0);
    g_api->fb_clear(0);
}

/* ── Painting ─────────────────────────────────────────────────────────── */

/* The appearance file holds "wallpaper=N" (written by Settings) */
static int appearance() {
    int clen = 0;
    const char* cfg = g_api->vfs_read_file(RITOS_APPEARANCE_FILE, &clen);
    if (!cfg || clen <= 0) return 0;
    const char* key = "wallpaper=";
    for (int i = 0; i + 10 <= clen; i++) {
        int k = 0;
        while (key[k] && cfg[i + k] == key[k]) k++;
        if (key[k]) continue;
        int v = 0, j = i + k;
        while (j < clen && cfg[j] >= '0' && cfg[j] <= '9') v = v * 10 + (cfg[j++] - '0');
        return v;
    }
    return cfg[0] == 'S' ? -1 : 0;           /* older files: S = solid colour */
}

/* Desktop shortcut: 48px icon centred in its slot, label below */
static void draw_icon_slot(int idx) {
    const Shortcut& sc = g_shortcuts[idx];
    int sx = slot_px(idx), sy = slot_py(idx);

    if (idx == g_hover_icon) {
        g_api->fb_fill_rounded_rect(sx, sy, SLOT_W - 8, SLOT_H - 6, 6, 0x33FFFFFFu);
        g_api->fb_stroke_rounded_rect(sx, sy, SLOT_W - 8, SLOT_H - 6, 6, 0x40FFFFFFu);
    }

    int ix = sx + (SLOT_W - 8 - ICON_PX) / 2;
    int iy = sy + 8;
    if (sc.icon) {
        g_api->fb_blit_argb_scaled(sc.icon, RBX_ICON_DIM, RBX_ICON_DIM, ix, iy, ICON_PX, ICON_PX);
    } else {
        g_api->fb_fill_rounded_rect(ix, iy, ICON_PX, ICON_PX, 8, fluent::ACCENT);
        char ch[2] = { sc.label[0], '\0' };
        int cw = g_api->fb_text_width(ch, RITOS_FONT_H2);
        g_api->fb_draw_text(ch, ix + (ICON_PX - cw) / 2, iy + 10,
                            RITOS_FONT_H2, 0xFFFFFFFFu);
    }
    /* Label centred below the icon with a soft shadow */
    const char* lbl = sc.label;
    int lw = g_api->fb_text_width(lbl, RITOS_FONT_SMALL);
    int lx = sx + (SLOT_W - 8 - lw) / 2; if (lx < sx - 14) lx = sx - 14;
    int ly = iy + ICON_PX + 6;
    g_api->fb_draw_text(lbl, lx + 1, ly + 1, RITOS_FONT_SMALL, C_LABEL_SH);
    g_api->fb_draw_text(lbl, lx,     ly,     RITOS_FONT_SMALL, C_LABEL);
}

static void draw_background() {
    g_api->window_begin_paint(g_background, 0, 0);
    g_last_appearance = appearance();
    bool want_wallpaper = g_last_appearance >= 0;
    if (want_wallpaper && g_api->wallpaper_get() != g_last_appearance)
        g_api->wallpaper_set(g_last_appearance);
    if (!(want_wallpaper && g_api->fb_draw_wallpaper()))
        g_api->fb_fill_rect(0, 0, g_sw, g_sh, C_DESK_SOLID);
    for (int i = 0; i < g_shortcut_count; i++) draw_icon_slot(i);
    g_api->window_present(g_background, 0, 0, 0, 0);
}

static void draw_panel() {
    if (!g_taskbar) return;
    clear_window(g_panel);
    g_api->window_begin_paint(g_panel, 0, panel_y());
    g_taskbar->draw(g_taskbar->instance);
    g_api->window_present(g_panel, 0, 0, 0, 0);
}

static void draw_menu() {
    if (!g_startmenu || !g_menu_open) return;
    clear_window(g_menu);
    g_api->window_begin_paint(g_menu, sm_x(), sm_y());
    g_startmenu->draw(g_startmenu->instance);
    g_api->window_present(g_menu, 0, 0, 0, 0);
}

static void set_control_center(bool open);
static void clock_tooltip(char* line1, char* line2, int max);

static void set_menu(bool open) {
    if (open == g_menu_open) return;
    if (open) set_control_center(false);
    /* The click that dismissed the menu (on the start button) must not
     * open it again right away */
    if (open && g_api->uptime_ms() - g_menu_dismissed_at < 150) return;
    g_menu_open = open;
    if (open) {
        draw_menu();
        g_api->window_set_state(g_menu, RITOS_WINDOW_SHOW);
    } else {
        g_api->window_set_state(g_menu, RITOS_WINDOW_HIDE);
    }
    draw_panel();
}

/* ── What the taskbar and start menu modules see ──────────────────────── */

static int  di_get_window_count()        { return g_task_count; }
static const char* di_get_window_title(int i) { return (i >= 0 && i < g_task_count) ? g_tasks[i].title : ""; }
static int  di_is_window_active(int i)   { return (i >= 0 && i < g_task_count && (g_tasks[i].flags & RITOS_WINDOW_FOCUSED)) ? 1 : 0; }
static int  di_is_window_visible(int i)  { return (i >= 0 && i < g_task_count && (g_tasks[i].flags & RITOS_WINDOW_VISIBLE)) ? 1 : 0; }
static int  di_is_window_minimized(int i){ return (i >= 0 && i < g_task_count && (g_tasks[i].flags & RITOS_WINDOW_MINIMIZED)) ? 1 : 0; }
static void di_toggle_window(int i)      { if (i >= 0 && i < g_task_count) g_api->window_set_state(g_tasks[i].id, RITOS_WINDOW_TOGGLE); }
static void di_launch_app(const char* t) { g_api->spawn(t); }
static int  di_get_mouse_x()             { return g_mouse_x < 0 ? -1 : g_mouse_x / 8; }
static int  di_get_mouse_y()             { return g_mouse_y < 0 ? -1 : g_mouse_y / 16; }
static int  di_get_mouse_px_x()          { return g_mouse_x; }
static int  di_get_mouse_px_y()          { return g_mouse_y; }
static int  di_is_start_menu_open()      { return g_menu_open ? 1 : 0; }
static void di_set_start_menu_open(int v){ set_menu(v != 0); }
static const unsigned int* di_get_window_icon(int i) {
    return (i >= 0 && i < g_task_count) ? (const unsigned int*)g_task_icons[i] : nullptr;
}

/* ── Quick settings ───────────────────────────────────────────────────── */

static int cc_x() { return g_sw - CC_W - 12; }
static int cc_y() { return g_sh - fluent::TASKBAR_H - CC_H - 12; }

/* Tiles: two rows of three */
enum { CC_DARK, CC_DISPLAY, CC_PERSONAL, CC_FILES, CC_MONITOR, CC_SETTINGS, CC_TILES };
static const char* const g_cc_names[CC_TILES] = {
    "Dark mode", "Display", "Personalize", "Files", "Monitor", "Settings" };
#define CC_TILE_W 104
#define CC_TILE_H 72
#define CC_PAD    16
#define CC_GAP    12
#define CC_FOOT_H 52

static int cc_tile_at(int x, int y) {
    for (int i = 0; i < CC_TILES; i++) {
        int tx = CC_PAD + (i % 3) * (CC_TILE_W + CC_GAP);
        int ty = CC_PAD + 28 + (i / 3) * (CC_TILE_H + CC_GAP);
        if (x >= tx && x < tx + CC_TILE_W && y >= ty && y < ty + CC_TILE_H) return i;
    }
    return -1;
}

static bool dark_mode() { return g_api->version >= 5 && g_api->theme_get(); }

/* Small line glyphs for the tiles */
static void cc_glyph(int i, int cx, int cy, uint32_t c) {
    switch (i) {
    case CC_DARK:                                     /* crescent moon */
        g_api->fb_fill_circle(cx, cy, 9, c);
        g_api->fb_fill_circle(cx + 5, cy - 4, 8, 0);
        break;
    case CC_DISPLAY:                                  /* monitor */
        g_api->fb_stroke_rounded_rect(cx - 11, cy - 9, 22, 15, 2, c);
        g_api->fb_fill_rect(cx - 1, cy + 6, 2, 4, c);
        g_api->fb_fill_rect(cx - 6, cy + 10, 12, 2, c);
        break;
    case CC_PERSONAL:                                 /* brush tip */
        g_api->fb_draw_line(cx - 8, cy + 8, cx + 7, cy - 7, 3, c);
        g_api->fb_fill_circle(cx - 8, cy + 8, 3, c);
        break;
    case CC_FILES:                                    /* folder */
        g_api->fb_fill_rounded_rect(cx - 11, cy - 8, 9, 5, 1, c);
        g_api->fb_stroke_rounded_rect(cx - 11, cy - 5, 22, 14, 2, c);
        break;
    case CC_MONITOR:                                  /* activity line */
        g_api->fb_draw_line(cx - 11, cy + 2, cx - 5, cy + 2, 2, c);
        g_api->fb_draw_line(cx - 5, cy + 2, cx - 1, cy - 8, 2, c);
        g_api->fb_draw_line(cx - 1, cy - 8, cx + 4, cy + 8, 2, c);
        g_api->fb_draw_line(cx + 4, cy + 8, cx + 7, cy, 2, c);
        g_api->fb_draw_line(cx + 7, cy, cx + 11, cy, 2, c);
        break;
    case CC_SETTINGS:                                 /* gear */
        for (int k = 0; k < 8; k++) {
            static const int dx[8] = { 0, 7, 10, 7, 0, -7, -10, -7 };
            static const int dy[8] = { -10, -7, 0, 7, 10, 7, 0, -7 };
            g_api->fb_fill_circle(cx + dx[k], cy + dy[k], 3, c);
        }
        g_api->fb_fill_circle(cx, cy, 8, c);
        g_api->fb_fill_circle(cx, cy, 3, 0);
        break;
    }
}

static void draw_control_center() {
    if (g_cc < 0 || !g_cc_open) return;
    fluent::sync_theme();
    clear_window(g_cc);
    g_api->window_begin_paint(g_cc, cc_x(), cc_y());
    int x0 = cc_x(), y0 = cc_y();
    fluent::rrect(x0, y0, CC_W, CC_H, 8, fluent::MENU_BG);
    fluent::stroke(x0, y0, CC_W, CC_H, 8, fluent::POPUP_LINE);
    fluent::text("Quick settings", fluent::TEXT, x0 + CC_PAD, y0 + 14, fluent::FONT_BOLD);

    bool dark = dark_mode();
    for (int i = 0; i < CC_TILES; i++) {
        int tx = x0 + CC_PAD + (i % 3) * (CC_TILE_W + CC_GAP);
        int ty = y0 + CC_PAD + 28 + (i / 3) * (CC_TILE_H + CC_GAP);
        bool on = i == CC_DARK && dark;
        bool hov = g_mouse_x >= tx && g_mouse_x < tx + CC_TILE_W &&
                   g_mouse_y >= ty && g_mouse_y < ty + CC_TILE_H;
        uint32_t fill = on ? (hov ? fluent::ACCENT_HOV : fluent::ACCENT)
                           : (hov ? fluent::HOVER : fluent::CARD_ALT);
        fluent::rrect(tx, ty, CC_TILE_W, CC_TILE_H, 6, fill);
        if (!on) fluent::stroke(tx, ty, CC_TILE_W, CC_TILE_H, 6, fluent::POPUP_LINE);
        uint32_t ink = on ? fluent::ON_ACCENT : fluent::TEXT;
        /* glyphs punch holes with colour 0: paint them over the fill */
        int gx = tx + CC_TILE_W / 2, gy = ty + 24;
        cc_glyph(i, gx, gy, ink);
        if (i == CC_DARK) g_api->fb_fill_circle(gx + 5, gy - 4, 8, fill | 0xFF000000u);
        if (i == CC_SETTINGS) g_api->fb_fill_circle(gx, gy, 3, fill | 0xFF000000u);
        fluent::text_centered(g_cc_names[i], ink, tx, CC_TILE_W, ty + 46, fluent::FONT_SMALL);
    }

    /* Footer: date on the left, power buttons on the right */
    int fy = y0 + CC_H - CC_FOOT_H;
    fluent::rect(x0 + 1, fy, CC_W - 2, CC_FOOT_H - 8, fluent::FOOTER);
    fluent::rrect(x0 + 1, fy + CC_FOOT_H - 16, CC_W - 2, 15, 7, fluent::FOOTER);
    char line[64], line2[8];
    clock_tooltip(line, line2, sizeof(line));
    fluent::text(line, fluent::TEXT_SEC, x0 + CC_PAD, fy + 17, fluent::FONT_SMALL);
    g_api->window_present(g_cc, 0, 0, 0, 0);
}

static void set_control_center(bool open) {
    if (g_cc < 0 || open == g_cc_open) return;
    if (open && g_api->uptime_ms() - g_cc_dismissed_at < 150) return;
    if (open && g_menu_open) set_menu(false);
    g_cc_open = open;
    if (open) {
        draw_control_center();
        g_api->window_set_state(g_cc, RITOS_WINDOW_SHOW);
    } else {
        g_api->window_set_state(g_cc, RITOS_WINDOW_HIDE);
    }
    draw_panel();
}

static int  di_is_control_center_open()        { return g_cc_open ? 1 : 0; }
static void di_set_control_center_open(int v)  { set_control_center(v != 0); }

static void control_center_click(int sx, int sy) {
    int i = cc_tile_at(sx - cc_x(), sy - cc_y());
    if (i < 0) return;
    switch (i) {
    case CC_DARK:
        if (g_api->version >= 5) g_api->theme_set(!dark_mode());
        draw_control_center();
        return;                          /* stays open */
    case CC_DISPLAY:  g_api->spawn_with("Settings", "display"); break;
    case CC_PERSONAL: g_api->spawn_with("Settings", "personalization"); break;
    case CC_FILES:    g_api->spawn("File Manager"); break;
    case CC_MONITOR:  g_api->spawn("System Monitor"); break;
    case CC_SETTINGS: g_api->spawn("Settings"); break;
    }
    set_control_center(false);
}

static Desktop_Interface g_di = {
    .get_window_count    = di_get_window_count,
    .get_window_title    = di_get_window_title,
    .is_window_active    = di_is_window_active,
    .is_window_visible   = di_is_window_visible,
    .is_window_minimized = di_is_window_minimized,
    .toggle_window       = di_toggle_window,
    .launch_app          = di_launch_app,
    .get_mouse_x         = di_get_mouse_x,
    .get_mouse_y         = di_get_mouse_y,
    .is_start_menu_open  = di_is_start_menu_open,
    .set_start_menu_open = di_set_start_menu_open,
    .get_mouse_px_x      = di_get_mouse_px_x,
    .get_mouse_px_y      = di_get_mouse_px_y,
    .get_window_icon     = di_get_window_icon,
    .is_control_center_open  = di_is_control_center_open,
    .set_control_center_open = di_set_control_center_open,
};

/* ── Taskbar geometry (same numbers as the taskbar module) ─────────────── */

#define TB_START_X  8
#define TB_BTN_W    40
#define TB_BTN_GAP  4
#define TB_WIN_X0   (TB_START_X + TB_BTN_W + TB_BTN_GAP + 8)
#define TB_CLOCK_W  96

/* Task index of the taskbar button at x, or -1 */
static int task_button_at(int x) {
    int bx = TB_WIN_X0;
    int max_x = g_sw - TB_CLOCK_W - TB_BTN_W;
    for (int i = 0; i < g_task_count; i++) {
        if (!(g_tasks[i].flags & RITOS_WINDOW_VISIBLE)) continue;
        if (bx + TB_BTN_W > max_x) break;
        if (x >= bx && x < bx + TB_BTN_W) return i;
        bx += TB_BTN_W + TB_BTN_GAP;
    }
    return -1;
}

static int task_button_x(int index) {
    int bx = TB_WIN_X0;
    for (int i = 0; i < g_task_count; i++) {
        if (!(g_tasks[i].flags & RITOS_WINDOW_VISIBLE)) continue;
        if (i == index) return bx;
        bx += TB_BTN_W + TB_BTN_GAP;
    }
    return bx;
}

/* ── Tooltips ─────────────────────────────────────────────────────────── */

static void append(char* dst, int max, const char* src) {
    int n = 0; while (dst[n]) n++;
    while (*src && n < max - 1) dst[n++] = *src++;
    dst[n] = '\0';
}

static void append_number(char* dst, int max, int value) {
    char tmp[12]; int n = 0;
    if (value == 0) tmp[n++] = '0';
    while (value > 0 && n < 11) { tmp[n++] = (char)('0' + value % 10); value /= 10; }
    char out[12]; int k = 0;
    while (n > 0) out[k++] = tmp[--n];
    out[k] = '\0';
    append(dst, max, out);
}


/* Day of the week, 0 = Sunday (Sakamoto) */
static int weekday(int y, int m, int d) {
    static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

static void clock_tooltip(char* line1, char* line2, int max) {
    static const char* const days[7] = { "Sunday", "Monday", "Tuesday", "Wednesday",
                                         "Thursday", "Friday", "Saturday" };
    static const char* const months[12] = { "January", "February", "March", "April",
        "May", "June", "July", "August", "September", "October", "November", "December" };
    int y = 0, m = 1, d = 1;
    g_api->get_date(&y, &m, &d);
    if (y < 100) y += 2000;
    if (m < 1 || m > 12) m = 1;
    int wd = weekday(y, m, d);
    line1[0] = line2[0] = '\0';
    append(line1, max, days[wd]); append(line1, max, ", ");
    append_number(line1, max, d); append(line1, max, " ");
    append(line1, max, months[m - 1]); append(line1, max, " ");
    append_number(line1, max, y);
    (void)line2;
}

static void hide_tooltip() {
    if (g_tip_window >= 0) g_api->window_destroy(g_tip_window);
    g_tip_window = -1;
}

static void show_tooltip() {
    hide_tooltip();
    char line1[96], line2[160];
    line1[0] = line2[0] = '\0';
    int anchor_x;
    if (g_tip_item == TIP_START) {
        append(line1, sizeof(line1), "Start");
        anchor_x = TB_START_X + TB_BTN_W / 2;
    } else if (g_tip_item == TIP_CLOCK) {
        clock_tooltip(line1, line2, sizeof(line2));
        anchor_x = g_sw - TB_CLOCK_W / 2 - 4;
    } else if (g_tip_item >= 0 && g_tip_item < g_task_count) {
        append(line1, sizeof(line1), g_tasks[g_tip_item].title);
        anchor_x = task_button_x(g_tip_item) + TB_BTN_W / 2;
    } else {
        return;
    }
    int lh = g_api->fb_font_height(RITOS_FONT_SMALL);
    int w1 = g_api->fb_text_width(line1, RITOS_FONT_SMALL);
    int w2 = line2[0] ? g_api->fb_text_width(line2, RITOS_FONT_SMALL) : 0;
    int w = (w1 > w2 ? w1 : w2) + 20;
    int h = (line2[0] ? lh * 2 + 4 : lh) + 14;
    int x = anchor_x - w / 2;
    if (x + w > g_sw - 6) x = g_sw - 6 - w;
    if (x < 6) x = 6;
    int y = panel_y() - h - 8;

    ritos_window_spec spec;
    spec.x = x; spec.y = y; spec.width = w; spec.height = h;
    spec.layer = RITOS_LAYER_POPUP;
    spec.flags = RITOS_WINDOW_SHADOW | RITOS_WINDOW_NO_INPUT;
    spec.title = "Tooltip";
    g_tip_window = g_api->window_create(&spec);
    if (g_tip_window < 0) return;
    g_api->window_begin_paint(g_tip_window, 0, 0);
    fluent::sync_theme();
    fluent::rrect(0, 0, w, h, 6, fluent::POPUP_BG);
    fluent::stroke(0, 0, w, h, 6, fluent::POPUP_LINE);
    fluent::text(line1, fluent::TEXT, 10, 7, fluent::FONT_SMALL);
    if (line2[0]) fluent::text(line2, fluent::TEXT_SEC, 10, 7 + lh + 4, fluent::FONT_SMALL);
    g_api->window_present(g_tip_window, 0, 0, 0, 0);
    g_api->window_set_state(g_tip_window, RITOS_WINDOW_SHOW);
}

/* The pointer moved over the taskbar: which button would a tooltip be for */
static void track_tooltip(int x) {
    int item = TIP_NONE;
    if (x >= TB_START_X && x < TB_START_X + TB_BTN_W) item = TIP_START;
    else if (x >= g_sw - TB_CLOCK_W - 4) item = TIP_CLOCK;
    else item = task_button_at(x);
    if (item == g_tip_item) return;
    hide_tooltip();
    g_tip_item = item;
    g_tip_due = item == TIP_NONE ? 0 : g_api->uptime_ms() + TIP_DELAY_MS;
}

static void cancel_tooltip() {
    hide_tooltip();
    g_tip_item = TIP_NONE;
    g_tip_due = 0;
}

/* ── Right-click menus ────────────────────────────────────────────────── */

static void desktop_menu(int x, int y) {
    static const ritos::MenuItem items[] = {
        { "Open Terminal",   CTX_TERMINAL,    true },
        { "File Manager",    CTX_FILES,       true },
        { "System Monitor",  CTX_MONITOR,     true },
        { nullptr,           0,               false },
        { "Personalize",     CTX_PERSONALIZE, true },
        { "Refresh",         CTX_REFRESH,     true },
    };
    g_context.open(items, 6, x, y);
}

static void taskbar_menu(int x, int y) {
    int i = task_button_at(x);
    if (i >= 0) {
        g_context_task = g_tasks[i].id;
        bool minimized = (g_tasks[i].flags & RITOS_WINDOW_MINIMIZED) != 0;
        const ritos::MenuItem items[] = {
            { minimized ? "Restore" : "Minimize",
              minimized ? CTX_TASK_RESTORE : CTX_TASK_MINIMIZE, true },
            { nullptr,        0,              false },
            { "Close window", CTX_TASK_CLOSE, true },
        };
        g_context.open(items, 3, x, y);
        return;
    }
    static const ritos::MenuItem items[] = {
        { "Show desktop",   CTX_SHOW_DESKTOP, true },
        { "System Monitor", CTX_MONITOR,      true },
    };
    g_context_task = -1;
    g_context.open(items, 2, x, y);
}

static void context_choice(int choice) {
    switch (choice) {
    case CTX_TERMINAL:     g_api->spawn("Terminal"); break;
    case CTX_FILES:        g_api->spawn("File Manager"); break;
    case CTX_MONITOR:      g_api->spawn("System Monitor"); break;
    case CTX_PERSONALIZE:  g_api->spawn("Settings"); break;
    case CTX_REFRESH:      load_shortcuts(); draw_background(); break;
    case CTX_TASK_RESTORE: g_api->window_set_state(g_context_task, RITOS_WINDOW_ACTIVATE); break;
    case CTX_TASK_MINIMIZE:g_api->window_set_state(g_context_task, RITOS_WINDOW_MINIMIZE); break;
    case CTX_TASK_CLOSE:   g_api->window_set_state(g_context_task, RITOS_WINDOW_CLOSE); break;
    case CTX_SHOW_DESKTOP:
        for (int i = 0; i < g_task_count; i++)
            g_api->window_set_state(g_tasks[i].id, RITOS_WINDOW_MINIMIZE);
        break;
    }
}

/* ── Events ───────────────────────────────────────────────────────────── */

static int icon_at(int x, int y) {
    for (int i = 0; i < g_shortcut_count; i++) {
        int sx = slot_px(i), sy = slot_py(i);
        if (x >= sx && x < sx + SLOT_W - 8 && y >= sy && y < sy + SLOT_H - 6) return i;
    }
    return -1;
}

static void background_event(const ritos_event& ev) {
    switch (ev.type) {
    case RITOS_EVENT_SETTINGS_CHANGED:
        draw_background();
        break;
    case RITOS_EVENT_MOUSE_MOVE:
    case RITOS_EVENT_MOUSE_LEAVE: {
        bool inside = ev.type == RITOS_EVENT_MOUSE_MOVE;
        g_mouse_x = inside ? ev.x : -1;
        g_mouse_y = inside ? ev.y : -1;
        int hover = inside ? icon_at(ev.x, ev.y) : -1;
        if (hover != g_hover_icon) {
            g_hover_icon = hover;
            draw_background();
        }
        break;
    }
    case RITOS_EVENT_MOUSE_DOWN: {
        if (ev.key & 2) { desktop_menu(ev.x, ev.y); break; }
        if (!(ev.key & 1)) break;
        int i = icon_at(ev.x, ev.y);
        /* A double click starts a program once */
        static int last_icon = -1;
        static uint32_t last_time = 0;
        uint32_t now = g_api->uptime_ms();
        if (i >= 0 && i == last_icon && now - last_time < 700) break;
        last_icon = i;
        last_time = now;
        if (i >= 0) {
            if (g_shortcuts[i].argument[0] && g_api->version >= 4)
                g_api->spawn_with(g_shortcuts[i].target, g_shortcuts[i].argument);
            else
                g_api->spawn(g_shortcuts[i].target);
        }
        break;
    }
    }
}

static void panel_event(const ritos_event& ev) {
    int sx = ev.x, sy = ev.y + panel_y();
    switch (ev.type) {
    case RITOS_EVENT_MOUSE_MOVE:
        g_mouse_x = sx; g_mouse_y = sy;
        track_tooltip(sx);
        draw_panel();
        break;
    case RITOS_EVENT_MOUSE_LEAVE:
        g_mouse_x = g_mouse_y = -1;
        cancel_tooltip();
        draw_panel();
        break;
    case RITOS_EVENT_MOUSE_DOWN:
        cancel_tooltip();
        if (ev.key & 2) { taskbar_menu(sx, sy); break; }
        if (!(ev.key & 1)) break;
        g_mouse_x = sx; g_mouse_y = sy;
        if (g_taskbar) g_taskbar->handle_click(g_taskbar->instance, sx, sy);
        draw_panel();
        break;
    case RITOS_EVENT_WINDOWS_CHANGED:
        refresh_tasks();
        draw_panel();
        break;
    case RITOS_EVENT_KEY:
        /* The Windows key: the system sends it to the taskbar */
        if (ev.key == RITOS_KEY_SUPER) {
            set_control_center(false);
            set_menu(!g_menu_open);
        }
        break;
    case RITOS_EVENT_SETTINGS_CHANGED:      /* theme */
        draw_panel();
        draw_menu();
        draw_control_center();
        break;
    }
}

static void control_center_event(const ritos_event& ev) {
    int sx = ev.x + cc_x(), sy = ev.y + cc_y();
    switch (ev.type) {
    case RITOS_EVENT_MOUSE_MOVE:
        g_mouse_x = sx; g_mouse_y = sy;
        draw_control_center();
        break;
    case RITOS_EVENT_MOUSE_LEAVE:
        g_mouse_x = g_mouse_y = -1;
        draw_control_center();
        break;
    case RITOS_EVENT_MOUSE_DOWN:
        if (ev.key & 1) control_center_click(sx, sy);
        break;
    case RITOS_EVENT_KEY:
        if (ev.key == 27) set_control_center(false);
        break;
    case RITOS_EVENT_DISMISS:
        g_cc_dismissed_at = g_api->uptime_ms();
        set_control_center(false);
        break;
    }
}

static void menu_event(const ritos_event& ev) {
    int sx = ev.x + sm_x(), sy = ev.y + sm_y();
    switch (ev.type) {
    case RITOS_EVENT_MOUSE_MOVE:
        g_mouse_x = sx; g_mouse_y = sy;
        draw_menu();
        break;
    case RITOS_EVENT_MOUSE_DOWN:
        if (!(ev.key & 1) || !g_startmenu) break;
        g_startmenu->handle_click(g_startmenu->instance, sx, sy);
        draw_menu();
        break;
    case RITOS_EVENT_KEY:
        if (ev.key == 27) { set_menu(false); break; }
        if (g_startmenu) g_startmenu->handle_key(g_startmenu->instance, (char)ev.key);
        draw_menu();
        break;
    case RITOS_EVENT_DISMISS:
        g_menu_dismissed_at = g_api->uptime_ms();
        set_menu(false);
        break;
    }
}

/* Once a second: the taskbar clock and a changed appearance setting */
static void tick() {
    int h = 0, m = 0, s = 0;
    g_api->get_time(&h, &m, &s);
    if (m != g_last_minute) {
        g_last_minute = m;
        draw_panel();
    }
    if (appearance() != g_last_appearance) draw_background();
}

static int create_window(int x, int y, int w, int h, int layer, uint32_t flags,
                         const char* title) {
    ritos_window_spec spec;
    spec.x = x; spec.y = y; spec.width = w; spec.height = h;
    spec.layer = layer;
    spec.flags = flags;
    spec.title = title;
    return g_api->window_create(&spec);
}

extern "C" void _start(const RitOS_API* api) {
    g_api = api;
    if (api->version < 3 || !api->fb_is_available()) return;

    g_sw = api->fb_get_width();
    g_sh = api->fb_get_height();
    g_icon_rows = (g_sh - fluent::TASKBAR_H - GRID_Y0) / SLOT_H;
    if (g_icon_rows < 1) g_icon_rows = 1;

    if (!api->vfs_exists(RITOS_APPEARANCE_FILE))
        api->vfs_write_file(RITOS_APPEARANCE_FILE, "W", 1);
    load_shortcuts();

    g_background = create_window(0, 0, g_sw, g_sh, RITOS_LAYER_BACKGROUND,
                                 RITOS_WINDOW_VISIBLE | RITOS_WINDOW_OPAQUE, "Desktop");
    g_panel = create_window(0, panel_y(), g_sw, fluent::TASKBAR_H, RITOS_LAYER_PANEL,
                            RITOS_WINDOW_VISIBLE, "Taskbar");
    g_menu = create_window(sm_x(), sm_y(), sm_w(), sm_h(), RITOS_LAYER_POPUP,
                           0, "Start");
    if (g_background < 0 || g_panel < 0 || g_menu < 0) return;
    g_cc = create_window(cc_x(), cc_y(), CC_W, CC_H, RITOS_LAYER_POPUP,
                         RITOS_WINDOW_SHADOW, "Quick settings");

    void* e;
    e = api->load_rbx("/system/shell/taskbar.rbx");
    if (e) g_taskbar = ((rbx_init_t)e)(api, &g_di);
    e = api->load_rbx("/system/shell/start_menu.rbx");
    if (e) g_startmenu = ((rbx_init_t)e)(api, &g_di);

    refresh_tasks();
    draw_background();
    draw_panel();

    ritos_event ev;
    uint32_t next_tick = api->uptime_ms() + 1000;
    for (;;) {
        uint32_t now = api->uptime_ms();
        uint32_t wake = next_tick;
        if (g_tip_due && (int32_t)(g_tip_due - wake) < 0) wake = g_tip_due;
        int32_t wait = (int32_t)(wake - now);
        int got = wait > 0 ? api->wait_event(&ev, (uint32_t)wait) : 0;

        now = api->uptime_ms();
        if (g_tip_due && (int32_t)(now - g_tip_due) >= 0) {
            g_tip_due = 0;
            show_tooltip();
        }
        if ((int32_t)(now - next_tick) >= 0) {
            next_tick = now + 1000;
            tick();
        }
        if (!got) continue;

        if (g_context.owns(ev.window)) {
            int choice = g_context.handle_event(ev);
            if (choice >= 0) context_choice(choice);
            continue;
        }
        if (ev.window == g_background)  background_event(ev);
        else if (ev.window == g_panel)  panel_event(ev);
        else if (ev.window == g_menu)   menu_event(ev);
        else if (ev.window == g_cc)     control_center_event(ev);
    }
}
