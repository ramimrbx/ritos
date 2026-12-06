/*
 * Settings - personalization, system and about pages.
 *
 * The wallpaper choice is kept in the user's appearance file
 * (wallpaper=N), which the desktop reads when it starts.
 */
#include <ritos.h>

#define W 820
#define H 540
#define NAV_W 220
#define PAGE_X (NAV_W + 32)
#define THUMB_W 168
#define THUMB_H 105
#define MAX_WALLPAPERS 6

#ifndef RITOS_USER_NAME
#define RITOS_USER_NAME "ramim"
#endif
#define APPEARANCE_FILE "/users/" RITOS_USER_NAME "/configuration/appearance.txt"

enum { PAGE_PERSONAL, PAGE_SYSTEM, PAGE_ABOUT, PAGES };

static int g_win, g_nav;
static int g_page_controls[PAGES][48];
static int g_page_count[PAGES];
static int g_current = PAGE_PERSONAL;

/* Personalization */
static int g_thumbs[MAX_WALLPAPERS], g_thumb_labels[MAX_WALLPAPERS];
static int g_wallpapers = 0;
static int g_preview;
static uint32_t* g_preview_pixels;

/* System */
static int g_mem_bar, g_mem_text, g_cpu_text, g_uptime_text, g_restart, g_shutdown;
static int g_pending = 0;        /* 1 restart, 2 shut down */

static const char* g_wallpaper_names[MAX_WALLPAPERS] = { "Bloom", "Dusk", "Aurora", "Wallpaper 4", "Wallpaper 5", "Wallpaper 6" };

static int add(int page, int id) {
	g_page_controls[page][g_page_count[page]++] = id;
	return id;
}

static int label(int page, int x, int y, int w, int h, const char* text, uint32_t style) {
	int id = add(page, ui_label(g_win, x, y, w, h, text));
	ui_style(g_win, id, style);
	return id;
}

static int card(int page, int x, int y, int w, int h) {
	int id = add(page, ui_card(g_win, x, y, w, h));
	ui_anchor(g_win, id, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_RIGHT);
	return id;
}

/* A row in a card: name on the left, value on the right */
static int row(int page, int y, const char* name, const char* value) {
	label(page, PAGE_X + 20, y, 240, 22, name, UI_TEXT_BODY);
	int v = label(page, PAGE_X + 260, y, W - PAGE_X - 300, 22, value, UI_TEXT_SECONDARY | UI_ALIGN_RIGHT);
	ui_anchor(g_win, v, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_RIGHT);
	return v;
}

/* ── Personalization ──────────────────────────────────────────────────── */

static void save_wallpaper(int index) {
	char text[32];
	int n = rt_format(text, sizeof(text), "wallpaper=%d\n", index);
	rt_file_write(APPEARANCE_FILE, text, n);
}

static void show_wallpaper(int index) {
	for (int i = 0; i < g_wallpapers; i++) {
		ui_set_value(g_win, g_thumbs[i], i == index);
		ui_style(g_win, g_thumb_labels[i], (i == index ? UI_TEXT_STRONG : UI_TEXT_SECONDARY) | UI_ALIGN_CENTER);
	}
	if (g_preview_pixels && rt_wallpaper_preview(index, g_preview_pixels, 480, 270))
		ui_set_image(g_win, g_preview, g_preview_pixels, 480, 270);
}

static void build_personal(void) {
	int p = PAGE_PERSONAL;
	label(p, PAGE_X, 20, 400, 32, "Personalization", UI_TEXT_TITLE);
	g_preview = add(p, ui_image(g_win, PAGE_X, 70, 288, 162));
	g_preview_pixels = (uint32_t*)malloc(480 * 270 * 4);
	label(p, PAGE_X + 308, 78, W - PAGE_X - 328, 26, "Background", UI_TEXT_SUBTITLE);
	label(p, PAGE_X + 308, 108, W - PAGE_X - 328, 80,
	      "Pick a picture for your desktop. The change shows right away and stays after a restart.",
	      UI_TEXT_SECONDARY | UI_TEXT_WRAP);

	label(p, PAGE_X, 256, 300, 22, "Choose a picture", UI_TEXT_STRONG);
	g_wallpapers = rt_wallpaper_count();
	if (g_wallpapers > MAX_WALLPAPERS) g_wallpapers = MAX_WALLPAPERS;
	uint32_t* pixels = (uint32_t*)malloc(THUMB_W * THUMB_H * 4);
	for (int i = 0; i < g_wallpapers; i++) {
		int x = PAGE_X + 4 + (i % 3) * (THUMB_W + 16);
		int y = 292 + (i / 3) * (THUMB_H + 44);
		g_thumbs[i] = add(p, ui_image(g_win, x, y, THUMB_W, THUMB_H));
		ui_style(g_win, g_thumbs[i], UI_STYLE_SUBTLE);
		if (pixels && rt_wallpaper_preview(i, pixels, THUMB_W, THUMB_H))
			ui_set_image(g_win, g_thumbs[i], pixels, THUMB_W, THUMB_H);
		g_thumb_labels[i] = label(p, x, y + THUMB_H + 8, THUMB_W, 20, g_wallpaper_names[i],
		                          UI_TEXT_SECONDARY | UI_ALIGN_CENTER);
	}
	free(pixels);
	show_wallpaper(rt_wallpaper());
}

/* ── System ───────────────────────────────────────────────────────────── */

static void update_system(void) {
	ritos_sysinfo s;
	if (!rt_sysinfo(&s)) return;
	char text[64];
	uint32_t used = (s.memory_total - s.memory_free) / (1024 * 1024);
	uint32_t total = s.memory_total / (1024 * 1024);
	rt_format(text, sizeof(text), "%u MB of %u MB in use", used, total);
	ui_set_text(g_win, g_mem_text, text);
	ui_set(g_win, g_mem_bar, UI_PROP_MAX, (int)total);
	ui_set_value(g_win, g_mem_bar, (int)used);
	rt_format(text, sizeof(text), "%u%%", s.cpu_load_permille / 10);
	ui_set_text(g_win, g_cpu_text, text);
	uint32_t t = s.uptime_ms / 1000;
	if (t >= 3600) rt_format(text, sizeof(text), "%u h %u min", t / 3600, (t / 60) % 60);
	else rt_format(text, sizeof(text), "%u min %u s", t / 60, t % 60);
	ui_set_text(g_win, g_uptime_text, text);
}

static void build_system(void) {
	int p = PAGE_SYSTEM;
	label(p, PAGE_X, 20, 400, 32, "System", UI_TEXT_TITLE);

	card(p, PAGE_X, 70, W - PAGE_X - 20, 112);
	label(p, PAGE_X + 20, 86, 200, 24, "Memory", UI_TEXT_SUBTITLE);
	g_mem_text = label(p, PAGE_X + 20, 116, 400, 22, "", UI_TEXT_SECONDARY);
	g_mem_bar = add(p, ui_progress(g_win, PAGE_X + 20, 146, W - PAGE_X - 60, 10));
	ui_anchor(g_win, g_mem_bar, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_RIGHT);

	card(p, PAGE_X, 194, W - PAGE_X - 20, 92);
	g_cpu_text = row(p, 208, "Processor load", "");
	g_uptime_text = row(p, 244, "Up time", "");

	card(p, PAGE_X, 298, W - PAGE_X - 20, 112);
	label(p, PAGE_X + 20, 314, 300, 24, "Power", UI_TEXT_SUBTITLE);
	label(p, PAGE_X + 20, 342, 360, 22, "Save your work before restarting.", UI_TEXT_SECONDARY);
	g_restart = add(p, ui_button(g_win, PAGE_X + 20, 370, 120, 32, "Restart"));
	g_shutdown = add(p, ui_button(g_win, PAGE_X + 148, 370, 120, 32, "Shut down"));
	ui_style(g_win, g_shutdown, UI_STYLE_DANGER);
}

/* ── About ────────────────────────────────────────────────────────────── */

static void build_about(void) {
	int p = PAGE_ABOUT;
	ritos_sysinfo s;
	rt_sysinfo(&s);
	label(p, PAGE_X, 20, 400, 32, "About", UI_TEXT_TITLE);

	card(p, PAGE_X, 70, W - PAGE_X - 20, 120);
	label(p, PAGE_X + 24, 84, 300, 66, "RitOS", UI_TEXT_DISPLAY | UI_TEXT_ACCENT);
	char text[64];
	rt_format(text, sizeof(text), "Version %s", s.version);
	label(p, PAGE_X + 26, 152, 300, 22, text, UI_TEXT_SECONDARY);

	card(p, PAGE_X, 202, W - PAGE_X - 20, 200);
	row(p, 218, "Kernel", "RitOS kernel, preemptive, protected memory");
	row(p, 254, "Processor", "x86 (i386), 32-bit");
	rt_format(text, sizeof(text), "%u MB", s.memory_total / (1024 * 1024));
	row(p, 290, "Memory", text);
	rt_format(text, sizeof(text), "%d × %d", s.screen_width, s.screen_height);
	row(p, 326, "Display", text);
	row(p, 362, "Programs", "RBX executables, RitOS SDK");

	label(p, PAGE_X, 418, W - PAGE_X - 20, 60,
	      "Programs reach the system only through the RitOS API. See the SDK documentation to build your own.",
	      UI_TEXT_CAPTION | UI_TEXT_SECONDARY | UI_TEXT_WRAP);
}

static void show_page(int page) {
	g_current = page;
	for (int p = 0; p < PAGES; p++)
		for (int i = 0; i < g_page_count[p]; i++) ui_show(g_win, g_page_controls[p][i], p == page);
	if (page == PAGE_SYSTEM) update_system();
}

int main(void) {
	g_win = ui_window("Settings", W, H, UI_WINDOW_RESIZABLE);
	if (g_win < 0) return 1;

	g_nav = ui_list(g_win, 12, 16, NAV_W, H - 32);
	ui_style(g_win, g_nav, UI_STYLE_NAV);
	ui_anchor(g_win, g_nav, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_BOTTOM);
	ui_list_add(g_win, g_nav, "Personalization", 0, UI_ICON_PALETTE);
	ui_list_add(g_win, g_nav, "System", 0, UI_ICON_SYSTEM);
	ui_list_add(g_win, g_nav, "About", 0, UI_ICON_INFO);
	ui_set_value(g_win, g_nav, PAGE_PERSONAL);

	build_personal();
	build_system();
	build_about();

	char argument[32];
	int start = PAGE_PERSONAL;
	if (rt_argument(argument, sizeof(argument))) {
		if (!strcmp(argument, "system")) start = PAGE_SYSTEM;
		else if (!strcmp(argument, "about")) start = PAGE_ABOUT;
	}
	ui_set_value(g_win, g_nav, start);
	show_page(start);

	ritos_event e;
	for (;;) {
		int got = ui_wait(&e, 1000);
		if (g_current == PAGE_SYSTEM) update_system();
		if (!got) continue;
		if (e.type == RITOS_EVENT_CLOSE) break;
		if (e.type == UI_EVENT_CHANGE && e.x == g_nav && e.y >= 0) show_page(e.y);
		if (e.type == UI_EVENT_CLICK) {
			for (int i = 0; i < g_wallpapers; i++)
				if (e.x == g_thumbs[i]) {
					rt_set_wallpaper(i);
					save_wallpaper(i);
					show_wallpaper(i);
				}
			if (e.x == g_restart) {
				g_pending = 1;
				ui_dialog(g_win, "Restart", "Restart the computer now?", "Restart|Cancel");
			} else if (e.x == g_shutdown) {
				g_pending = 2;
				ui_dialog(g_win, "Shut down", "Turn off the computer now?", "Shut down|Cancel");
			}
		}
		if (e.type == UI_EVENT_DIALOG && e.x == 0) {
			if (g_pending == 1) rt_reboot();
			if (g_pending == 2) rt_shutdown();
		}
	}
	return 0;
}
