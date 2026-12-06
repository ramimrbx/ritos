// SPDX-License-Identifier: GPL-2.0-only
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

enum { PAGE_PERSONAL, PAGE_DISPLAY, PAGE_NETWORK, PAGE_DEVICES, PAGE_SYSTEM, PAGE_ABOUT, PAGES };

static int g_win, g_nav;
static int g_page_controls[PAGES][48];
static int g_page_count[PAGES];
static int g_current = PAGE_PERSONAL;

/* Personalization */
static int g_thumbs[MAX_WALLPAPERS], g_thumb_labels[MAX_WALLPAPERS];
static int g_wallpapers = 0;
static int g_preview;
static uint32_t* g_preview_pixels;

/* Personalization: colours */
static int g_dark_toggle;

/* Display */
#define MAX_MODES 16
static const int g_scales[5] = { 100, 125, 150, 175, 200 };
static int g_modes_list, g_scale_buttons[5], g_apply, g_display_now;
static ritos_display_mode g_modes[MAX_MODES];
static int g_mode_count = 0, g_pick_scale = 100;
static ritos_display_mode g_previous;      /* to go back to */
static int g_keep_dialog = -1;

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
	label(page, PAGE_X + 20, y, 170, 22, name, UI_TEXT_BODY);
	int v = label(page, PAGE_X + 190, y, W - PAGE_X - 230, 22, value, UI_TEXT_SECONDARY | UI_ALIGN_RIGHT);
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

	int y = 292 + ((g_wallpapers + 2) / 3) * (THUMB_H + 44) + 4;
	label(p, PAGE_X, y, 300, 22, "Colours", UI_TEXT_STRONG);
	g_dark_toggle = add(p, ui_toggle(g_win, PAGE_X, y + 30, 300, 28, "Dark mode"));
	ui_set_value(g_win, g_dark_toggle, rt_dark_mode());
}

/* ── Display ──────────────────────────────────────────────────────────── */

static void show_display(void) {
	ritos_display_mode now;
	rt_display(&now);
	ui_list_clear(g_win, g_modes_list);
	g_mode_count = rt_display_modes(g_modes, MAX_MODES);
	int current = -1;
	for (int i = 0; i < g_mode_count; i++) {
		char text[48];
		rt_format(text, sizeof(text), "%d × %d", g_modes[i].width, g_modes[i].height);
		int is_now = g_modes[i].width == now.width && g_modes[i].height == now.height;
		ui_list_add(g_win, g_modes_list, text, is_now ? "Current" : (i == 0 ? "Largest" : ""), UI_ICON_DESKTOP);
		if (is_now) current = i;
	}
	ui_set_value(g_win, g_modes_list, current);
	g_pick_scale = now.scale;
	for (int i = 0; i < 5; i++)
		ui_style(g_win, g_scale_buttons[i], g_scales[i] == g_pick_scale ? UI_STYLE_ACCENT : 0);
	char text[96];
	rt_format(text, sizeof(text), "Now: %d × %d at %d%%, programs see %d × %d", now.width, now.height,
	          now.scale, now.width * 100 / now.scale, now.height * 100 / now.scale);
	ui_set_text(g_win, g_display_now, text);
}

static void build_display(void) {
	int p = PAGE_DISPLAY;
	label(p, PAGE_X, 20, 400, 32, "Display", UI_TEXT_TITLE);

	card(p, PAGE_X, 70, W - PAGE_X - 20, 236);
	label(p, PAGE_X + 20, 84, 300, 24, "Screen resolution", UI_TEXT_SUBTITLE);
	g_modes_list = add(p, ui_list(g_win, PAGE_X + 12, 114, W - PAGE_X - 44, 184));
	ui_anchor(g_win, g_modes_list, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_RIGHT);

	card(p, PAGE_X, 318, W - PAGE_X - 20, 104);
	label(p, PAGE_X + 20, 332, 300, 24, "Scale", UI_TEXT_SUBTITLE);
	label(p, PAGE_X + 140, 336, W - PAGE_X - 180, 20, "Makes text and windows bigger",
	      UI_TEXT_SECONDARY | UI_TEXT_CAPTION);
	for (int i = 0; i < 5; i++) {
		char text[8];
		rt_format(text, sizeof(text), "%d%%", g_scales[i]);
		g_scale_buttons[i] = add(p, ui_button(g_win, PAGE_X + 20 + i * 84, 368, 76, 34, text));
	}

	g_apply = add(p, ui_button(g_win, PAGE_X, 438, 120, 34, "Apply"));
	ui_style(g_win, g_apply, UI_STYLE_ACCENT);
	g_display_now = label(p, PAGE_X + 136, 446, W - PAGE_X - 156, 20, "", UI_TEXT_SECONDARY | UI_TEXT_CAPTION);
}

static void apply_display(void) {
	int i = ui_value(g_win, g_modes_list);
	ritos_display_mode now;
	rt_display(&now);
	int w = (i >= 0 && i < g_mode_count) ? g_modes[i].width : now.width;
	int h = (i >= 0 && i < g_mode_count) ? g_modes[i].height : now.height;
	if (w == now.width && h == now.height && g_pick_scale == now.scale) return;
	/* The interface at that scale must still fit a usable screen */
	if (w * 100 / g_pick_scale < 800 || h * 100 / g_pick_scale < 560) {
		ui_dialog(g_win, "Display", "That scale makes the screen too small to use at this resolution.", "OK");
		return;
	}
	g_previous = now;
	if (!rt_set_display(w, h, g_pick_scale)) {
		ui_dialog(g_win, "Display", "The display could not switch to that mode.", "OK");
		show_display();
		return;
	}
	show_display();
	g_keep_dialog = ui_dialog(g_win, "Display", "Keep these display settings?", "Keep|Revert");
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

/* ── Network ──────────────────────────────────────────────────────────── */

static int g_net_state, g_net_adapter, g_net_address, g_net_gateway, g_net_dns, g_net_mac, g_net_traffic;

static void update_network(void) {
	ritos_net_info n;
	rt_net_info(&n);
	char text[96], a[20], b[20];
	if (!n.present) {
		ui_set_text(g_win, g_net_state, "No network card");
		ui_set_text(g_win, g_net_adapter, "No supported card found");
		return;
	}
	ui_set_text(g_win, g_net_state, !n.link ? "Cable unplugged" : n.configured ? "Connected" : "Connecting...");
	ui_set_text(g_win, g_net_adapter, n.adapter);
	rt_ip_text(n.address, a, sizeof(a));
	rt_ip_text(n.netmask, b, sizeof(b));
	if (n.configured) rt_format(text, sizeof(text), "%s  (mask %s)", a, b);
	else rt_copy(text, "-", sizeof(text));
	ui_set_text(g_win, g_net_address, text);
	rt_ip_text(n.gateway, a, sizeof(a));
	ui_set_text(g_win, g_net_gateway, n.configured ? a : "-");
	rt_ip_text(n.dns, a, sizeof(a));
	ui_set_text(g_win, g_net_dns, n.configured ? a : "-");
	rt_format(text, sizeof(text), "%02x:%02x:%02x:%02x:%02x:%02x", n.mac[0], n.mac[1], n.mac[2], n.mac[3], n.mac[4], n.mac[5]);
	ui_set_text(g_win, g_net_mac, text);
	rt_format(text, sizeof(text), "%u sent, %u received", n.sent, n.received);
	ui_set_text(g_win, g_net_traffic, text);
}

static void build_network(void) {
	int p = PAGE_NETWORK;
	label(p, PAGE_X, 20, 400, 32, "Network", UI_TEXT_TITLE);

	card(p, PAGE_X, 70, W - PAGE_X - 20, 270);
	label(p, PAGE_X + 20, 84, 200, 24, "Ethernet", UI_TEXT_SUBTITLE);
	g_net_state = label(p, PAGE_X + 220, 88, W - PAGE_X - 260, 20, "", UI_TEXT_ACCENT | UI_ALIGN_RIGHT);
	ui_anchor(g_win, g_net_state, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_RIGHT);
	g_net_adapter = row(p, 120, "Adapter", "");
	g_net_address = row(p, 152, "IP address", "");
	g_net_gateway = row(p, 184, "Gateway", "");
	g_net_dns     = row(p, 216, "DNS server", "");
	g_net_mac     = row(p, 248, "Hardware address", "");
	g_net_traffic = row(p, 280, "Frames", "");

	card(p, PAGE_X, 352, W - PAGE_X - 20, 96);
	label(p, PAGE_X + 20, 366, 200, 24, "Wi-Fi", UI_TEXT_SUBTITLE);
	label(p, PAGE_X + 20, 396, W - PAGE_X - 60, 44,
	      "No Wi-Fi adapter RitOS can drive yet. Wired Ethernet works (Intel PRO/1000, "
	      "AMD PCnet, Realtek RTL8139), which is also what virtual machines use.", UI_TEXT_SECONDARY | UI_TEXT_CAPTION | UI_TEXT_WRAP);
}

/* ── Devices ──────────────────────────────────────────────────────────── */

static int g_device_list;

static void update_devices(void) {
	char* list = (char*)malloc(8192);
	if (!list) return;
	rt_devices(list, 8192);
	ui_list_clear(g_win, g_device_list);
	char* line = list;
	while (*line) {
		char* end = strchr(line, '\n');
		if (end) *end = '\0';
		char* name = strchr(line, '|');
		char* detail = name ? strchr(name + 1, '|') : 0;
		if (name) *name++ = '\0';
		if (detail) *detail++ = '\0';
		char title[160];
		if (!strcmp(line, "PCI")) rt_copy(title, name ? name : "", sizeof(title));
		else rt_format(title, sizeof(title), "%s: %s", line, name ? name : "");
		int icon = UI_ICON_SYSTEM;
		if (!strcmp(line, "Display")) icon = UI_ICON_DESKTOP;
		else if (!strcmp(line, "Network")) icon = UI_ICON_NETWORK;
		else if (!strcmp(line, "Keyboard") || !strcmp(line, "Mouse") || !strcmp(line, "USB device") || !strcmp(line, "USB hub")) icon = UI_ICON_USB;
		else if (!strcmp(line, "Disk") || !strcmp(line, "USB drive")) icon = UI_ICON_DISK;
		ui_list_add(g_win, g_device_list, title, detail ? detail : "", icon);
		if (!end) break;
		line = end + 1;
	}
	free(list);
}

static void build_devices(void) {
	int p = PAGE_DEVICES;
	label(p, PAGE_X, 20, 400, 32, "Devices", UI_TEXT_TITLE);
	label(p, PAGE_X, 56, W - PAGE_X - 20, 20, "Hardware RitOS found. USB devices can be plugged in and out while it runs.",
	      UI_TEXT_SECONDARY | UI_TEXT_CAPTION);
	g_device_list = add(p, ui_list(g_win, PAGE_X, 84, W - PAGE_X - 20, H - 100));
	ui_anchor(g_win, g_device_list, UI_ANCHOR_ALL);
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
	if (page == PAGE_DISPLAY) show_display();
	for (int p = 0; p < PAGES; p++)
		for (int i = 0; i < g_page_count[p]; i++) ui_show(g_win, g_page_controls[p][i], p == page);
	if (page == PAGE_SYSTEM) update_system();
	if (page == PAGE_NETWORK) update_network();
	if (page == PAGE_DEVICES) update_devices();
}

int main(void) {
	g_win = ui_window("Settings", W, H, UI_WINDOW_RESIZABLE);
	if (g_win < 0) return 1;

	g_nav = ui_list(g_win, 12, 16, NAV_W, H - 32);
	ui_style(g_win, g_nav, UI_STYLE_NAV);
	ui_anchor(g_win, g_nav, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_BOTTOM);
	ui_list_add(g_win, g_nav, "Personalization", 0, UI_ICON_PALETTE);
	ui_list_add(g_win, g_nav, "Display", 0, UI_ICON_DESKTOP);
	ui_list_add(g_win, g_nav, "Network", 0, UI_ICON_NETWORK);
	ui_list_add(g_win, g_nav, "Devices", 0, UI_ICON_USB);
	ui_list_add(g_win, g_nav, "System", 0, UI_ICON_SYSTEM);
	ui_list_add(g_win, g_nav, "About", 0, UI_ICON_INFO);
	ui_set_value(g_win, g_nav, PAGE_PERSONAL);

	build_personal();
	build_display();
	build_network();
	build_devices();
	build_system();
	build_about();

	char argument[32];
	int start = PAGE_PERSONAL;
	if (rt_argument(argument, sizeof(argument))) {
		if (!strcmp(argument, "system")) start = PAGE_SYSTEM;
		else if (!strcmp(argument, "display")) start = PAGE_DISPLAY;
		else if (!strcmp(argument, "about")) start = PAGE_ABOUT;
		else if (!strcmp(argument, "network")) start = PAGE_NETWORK;
		else if (!strcmp(argument, "devices")) start = PAGE_DEVICES;
	}
	ui_set_value(g_win, g_nav, start);
	show_page(start);

	ritos_event e;
	for (;;) {
		int got = ui_wait(&e, 1000);
		if (g_current == PAGE_SYSTEM) update_system();
		if (g_current == PAGE_NETWORK) update_network();
		static uint32_t devices_at;
		if (g_current == PAGE_DEVICES && rt_uptime_ms() - devices_at > 3000) {
			devices_at = rt_uptime_ms();
			update_devices();
		}
		if (!got) continue;
		if (e.type == RITOS_EVENT_CLOSE) break;
		if (e.type == UI_EVENT_CHANGE && e.x == g_nav && e.y >= 0) show_page(e.y);
		if (e.type == UI_EVENT_CHANGE && e.x == g_dark_toggle) rt_set_dark_mode(e.y);
		if (e.type == RITOS_EVENT_SETTINGS_CHANGED) {
			/* the theme may have been switched elsewhere (quick settings) */
			ui_set_value(g_win, g_dark_toggle, rt_dark_mode());
			if (g_current == PAGE_DISPLAY) show_display();
		}
		if (e.type == UI_EVENT_CLICK) {
			for (int i = 0; i < g_wallpapers; i++)
				if (e.x == g_thumbs[i]) {
					rt_set_wallpaper(i);
					save_wallpaper(i);
					show_wallpaper(i);
				}
			for (int i = 0; i < 5; i++)
				if (e.x == g_scale_buttons[i]) {
					g_pick_scale = g_scales[i];
					for (int k = 0; k < 5; k++)
						ui_style(g_win, g_scale_buttons[k], k == i ? UI_STYLE_ACCENT : 0);
				}
			if (e.x == g_apply) apply_display();
			if (e.x == g_restart) {
				g_pending = 1;
				ui_dialog(g_win, "Restart", "Restart the computer now?", "Restart|Cancel");
			} else if (e.x == g_shutdown) {
				g_pending = 2;
				ui_dialog(g_win, "Shut down", "Turn off the computer now?", "Shut down|Cancel");
			}
		}
		if (e.type == UI_EVENT_DIALOG && e.y == g_keep_dialog) {
			g_keep_dialog = -1;
			if (e.x != 0) {                      /* Revert, or closed */
				rt_set_display(g_previous.width, g_previous.height, g_previous.scale);
				show_display();
			}
			continue;
		}
		if (e.type == UI_EVENT_DIALOG && e.x == 0) {
			if (g_pending == 1) rt_reboot();
			if (g_pending == 2) rt_shutdown();
		}
	}
	return 0;
}
