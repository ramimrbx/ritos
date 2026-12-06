#include <ritos/window.hpp>
#include <rit/user_profile.h>
#include <ritos/fluent.hpp>
#include <rit/system.hpp>
#include <rit/rbx_module.h>
#include <rit/rbx_format.h>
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
#define ICON_PX  48   /* embedded 32x32 icons drawn scaled to 48x48 */

struct Shortcut {
    char label[24];
    char target[64];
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

        sc.icon = rbx_icon(sc.target);
        g_shortcut_count++;
    }
}

/* ── Shell state ──────────────────────────────────────────────────────── */

static int g_sw = 0, g_sh = 0;
static int g_background = -1, g_panel = -1, g_menu = -1;
static rbx_module* g_taskbar   = nullptr;
static rbx_module* g_startmenu = nullptr;

static bool     g_menu_open = false;
static uint32_t g_menu_dismissed_at = 0;   /* ms; see set_menu() */

static int g_mouse_x = -1, g_mouse_y = -1; /* screen coordinates */
static int g_hover_icon = -1;
static int g_last_minute = -1;
static char g_last_appearance = 0;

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
    ritos_window_info info;
    if (g_api->window_info(id, &info) && info.pixels)
        memset(info.pixels, 0, (size_t)info.width * info.height * 4);
}

/* ── Painting ─────────────────────────────────────────────────────────── */

static char appearance() {
    int clen = 0;
    const char* cfg = g_api->vfs_read_file(RITOS_APPEARANCE_FILE, &clen);
    return (cfg && clen > 0) ? cfg[0] : 'W';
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
        g_api->fb_blit_argb_scaled(sc.icon, 32, 32, ix, iy, ICON_PX, ICON_PX);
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
    bool want_wallpaper = g_last_appearance != 'S';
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

static void set_menu(bool open) {
    if (open == g_menu_open) return;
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
};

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
        if (!(ev.key & 1)) break;
        int i = icon_at(ev.x, ev.y);
        if (i >= 0) g_api->spawn(g_shortcuts[i].target);
        break;
    }
    }
}

static void panel_event(const ritos_event& ev) {
    int sx = ev.x, sy = ev.y + panel_y();
    switch (ev.type) {
    case RITOS_EVENT_MOUSE_MOVE:
        g_mouse_x = sx; g_mouse_y = sy;
        draw_panel();
        break;
    case RITOS_EVENT_MOUSE_LEAVE:
        g_mouse_x = g_mouse_y = -1;
        draw_panel();
        break;
    case RITOS_EVENT_MOUSE_DOWN:
        if (!(ev.key & 1)) break;
        g_mouse_x = sx; g_mouse_y = sy;
        if (g_taskbar) g_taskbar->handle_click(g_taskbar->instance, sx, sy);
        draw_panel();
        break;
    case RITOS_EVENT_WINDOWS_CHANGED:
        refresh_tasks();
        draw_panel();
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

    void* e;
    e = api->load_rbx("/system/shell/taskbar.rbx");
    if (e) g_taskbar = ((rbx_init_t)e)(api, &g_di);
    e = api->load_rbx("/system/shell/start_menu.rbx");
    if (e) g_startmenu = ((rbx_init_t)e)(api, &g_di);

    refresh_tasks();
    draw_background();
    draw_panel();

    ritos_event ev;
    for (;;) {
        if (!api->wait_event(&ev, 1000)) { tick(); continue; }
        if (ev.window == g_background)  background_event(ev);
        else if (ev.window == g_panel)  panel_event(ev);
        else if (ev.window == g_menu)   menu_event(ev);
    }
}
