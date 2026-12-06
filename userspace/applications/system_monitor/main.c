// SPDX-License-Identifier: GPL-2.0-only
/*
 * System Monitor - processor and memory use over time, and the running
 * programs (with End task).
 */
#include <ritos.h>

#define W 700
#define H 520
#define HISTORY 60
#define GRAPH_H 150

static int g_win;
static int g_tab_perf, g_tab_proc;
static int g_page = 0;

/* Performance */
static int g_perf[24], g_perf_n = 0;
static int g_cpu_value, g_cpu_graph, g_mem_value, g_mem_bar, g_mem_detail;
static int g_uptime, g_procs, g_screen, g_version;
static int g_cpu_hist[HISTORY], g_mem_hist[HISTORY];

/* Processes */
static int g_proc[8], g_proc_n = 0;
static int g_list, g_end, g_count;
static ritos_process_info g_info[64];
static int g_info_n = 0;

static void perf(int id) { g_perf[g_perf_n++] = id; }
static void proc(int id) { g_proc[g_proc_n++] = id; }

static void graph(int canvas, const int* values, uint32_t line, uint32_t fill) {
	int w = ui_get(g_win, canvas, UI_PROP_WIDTH), h = ui_get(g_win, canvas, UI_PROP_HEIGHT);
	if (w < 10 || h < 10 || !ui_canvas_begin(g_win, canvas)) return;
	int dark = rt_dark_mode();
	if (dark) { line = 0xFF4CC2FFu; fill = 0x304CC2FFu; }
	gfx_clear(dark ? 0xFF1F1F1Fu : 0xFFFFFFFFu);
	for (int i = 1; i < 4; i++) gfx_rect(0, h * i / 4, w, 1, dark ? 0x14FFFFFFu : 0x0F000000u);
	for (int i = 1; i < 6; i++) gfx_rect(w * i / 6, 0, 1, h, dark ? 0x0FFFFFFFu : 0x0A000000u);
	int px = 0, py = 0;
	for (int i = 0; i < HISTORY; i++) {
		int x = w * i / (HISTORY - 1);
		int y = h - 2 - values[i] * (h - 4) / 1000;
		/* area under the line, column by column */
		if (i > 0)
			for (int cx = px; cx < x; cx++) {
				int cy = py + (y - py) * (cx - px) / (x - px ? x - px : 1);
				gfx_rect(cx, cy, 1, h - cy, fill);
			}
		if (i > 0) gfx_line(px, py, x, y, 2, line);
		px = x; py = y;
	}
	gfx_round_outline(0, 0, w, h, 0, dark ? 0x26FFFFFFu : 0x1F000000u);
	ui_canvas_end(g_win, canvas);
}

static void format_kb(uint32_t kb, char* out, int size) {
	if (kb >= 1024 * 10) rt_format(out, size, "%u MB", kb / 1024);
	else if (kb >= 1024) rt_format(out, size, "%u.%u MB", kb / 1024, (kb % 1024) * 10 / 1024);
	else rt_format(out, size, "%u KB", kb);
}

static void update_perf(void) {
	ritos_sysinfo s;
	if (!rt_sysinfo(&s)) return;
	memmove(g_cpu_hist, g_cpu_hist + 1, sizeof(int) * (HISTORY - 1));
	memmove(g_mem_hist, g_mem_hist + 1, sizeof(int) * (HISTORY - 1));
	uint32_t used = s.memory_total - s.memory_free;
	g_cpu_hist[HISTORY - 1] = (int)s.cpu_load_permille;
	g_mem_hist[HISTORY - 1] = s.memory_total ? (int)((uint64_t)used * 1000 / s.memory_total) : 0;

	char text[64], a[16], b[16];
	rt_format(text, sizeof(text), "%u%%", s.cpu_load_permille / 10);
	ui_set_text(g_win, g_cpu_value, text);
	format_kb(used / 1024, a, sizeof(a));
	format_kb(s.memory_total / 1024, b, sizeof(b));
	rt_format(text, sizeof(text), "%s / %s", a, b);
	ui_set_text(g_win, g_mem_value, text);
	ui_set(g_win, g_mem_bar, UI_PROP_MAX, 1000);
	ui_set_value(g_win, g_mem_bar, g_mem_hist[HISTORY - 1]);
	format_kb(s.memory_free / 1024, a, sizeof(a));
	rt_format(text, sizeof(text), "%s available  •  %u%% in use", a, g_mem_hist[HISTORY - 1] / 10);
	ui_set_text(g_win, g_mem_detail, text);

	uint32_t t = s.uptime_ms / 1000;
	rt_format(text, sizeof(text), "%u:%02u:%02u", t / 3600, (t / 60) % 60, t % 60);
	ui_set_text(g_win, g_uptime, text);
	rt_format(text, sizeof(text), "%d", s.processes);
	ui_set_text(g_win, g_procs, text);
	rt_format(text, sizeof(text), "%d × %d", s.screen_width, s.screen_height);
	ui_set_text(g_win, g_screen, text);
	rt_format(text, sizeof(text), "RitOS %s", s.version);
	ui_set_text(g_win, g_version, text);
	if (g_page == 0) graph(g_cpu_graph, g_cpu_hist, 0xFF0067C0u, 0x260067C0u);
}

static void update_processes(void) {
	int selected = ui_value(g_win, g_list);
	int selected_pid = (selected >= 0 && selected < g_info_n) ? g_info[selected].pid : -1;
	int scroll = ui_get(g_win, g_list, UI_PROP_SCROLL);
	g_info_n = rt_processes(g_info, 64);
	ui_list_clear(g_win, g_list);
	int new_selection = -1;
	for (int i = 0; i < g_info_n; i++) {
		char name[40], detail[48], mem[16];
		rt_copy(name, g_info[i].name, sizeof(name));
		char* dot = strrchr(name, '.');
		if (dot && !strcmp(dot, ".rbx")) *dot = '\0';
		for (char* c = name; *c; c++) if (*c == '_') *c = ' ';
		if (name[0] >= 'a' && name[0] <= 'z') name[0] = (char)(name[0] - 32);
		format_kb(g_info[i].memory_kb, mem, sizeof(mem));
		rt_format(detail, sizeof(detail), "PID %d   %s", g_info[i].pid, mem);
		ui_list_add(g_win, g_list, name, detail, g_info[i].windows ? UI_ICON_APP : UI_ICON_SYSTEM);
		if (g_info[i].pid == selected_pid) new_selection = i;
	}
	ui_set_value(g_win, g_list, new_selection);
	ui_set(g_win, g_list, UI_PROP_SCROLL, scroll);
	ui_enable(g_win, g_end, new_selection >= 0 && g_info[new_selection].pid > 1);
	char text[48];
	rt_format(text, sizeof(text), "%d programs running", g_info_n);
	ui_set_text(g_win, g_count, text);
}

static void show_page(int page) {
	g_page = page;
	ui_style(g_win, g_tab_perf, page == 0 ? UI_STYLE_ACCENT : UI_STYLE_SUBTLE);
	ui_style(g_win, g_tab_proc, page == 1 ? UI_STYLE_ACCENT : UI_STYLE_SUBTLE);
	for (int i = 0; i < g_perf_n; i++) ui_show(g_win, g_perf[i], page == 0);
	for (int i = 0; i < g_proc_n; i++) ui_show(g_win, g_proc[i], page == 1);
	if (page == 0) update_perf(); else update_processes();
}

static int stat_card(int x, int y, int w, const char* title) {
	perf(ui_card(g_win, x, y, w, 76));
	int t = ui_label(g_win, x + 16, y + 12, w - 32, 20, title);
	ui_style(g_win, t, UI_TEXT_CAPTION | UI_TEXT_SECONDARY);
	perf(t);
	int v = ui_label(g_win, x + 16, y + 34, w - 32, 30, "");
	ui_style(g_win, v, UI_TEXT_SUBTITLE);
	perf(v);
	return v;
}

int main(void) {
	g_win = ui_window("System Monitor", W, H, UI_WINDOW_RESIZABLE);
	if (g_win < 0) return 1;

	g_tab_perf = ui_button(g_win, 20, 16, 120, 32, "Performance");
	g_tab_proc = ui_button(g_win, 144, 16, 120, 32, "Processes");

	/* Performance: processor card with a graph, memory card, small stats */
	int c = ui_card(g_win, 20, 64, W - 40, 236);
	ui_anchor(g_win, c, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_RIGHT);
	perf(c);
	int l = ui_label(g_win, 40, 80, 200, 24, "Processor");
	ui_style(g_win, l, UI_TEXT_SUBTITLE);
	perf(l);
	g_cpu_value = ui_label(g_win, W - 240, 80, 200, 24, "");
	ui_style(g_win, g_cpu_value, UI_TEXT_SUBTITLE | UI_TEXT_ACCENT | UI_ALIGN_RIGHT);
	ui_anchor(g_win, g_cpu_value, UI_ANCHOR_RIGHT | UI_ANCHOR_TOP);
	perf(g_cpu_value);
	g_cpu_graph = ui_canvas(g_win, 40, 116, W - 80, GRAPH_H);
	ui_anchor(g_win, g_cpu_graph, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_RIGHT);
	perf(g_cpu_graph);
	l = ui_label(g_win, 40, 272, 300, 18, "Last 60 seconds");
	ui_style(g_win, l, UI_TEXT_CAPTION | UI_TEXT_SECONDARY);
	perf(l);

	c = ui_card(g_win, 20, 312, W - 40, 96);
	ui_anchor(g_win, c, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_RIGHT);
	perf(c);
	l = ui_label(g_win, 40, 326, 200, 24, "Memory");
	ui_style(g_win, l, UI_TEXT_SUBTITLE);
	perf(l);
	g_mem_value = ui_label(g_win, W - 300, 326, 260, 24, "");
	ui_style(g_win, g_mem_value, UI_TEXT_STRONG | UI_ALIGN_RIGHT);
	ui_anchor(g_win, g_mem_value, UI_ANCHOR_RIGHT | UI_ANCHOR_TOP);
	perf(g_mem_value);
	g_mem_bar = ui_progress(g_win, 40, 358, W - 80, 10);
	ui_anchor(g_win, g_mem_bar, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_RIGHT);
	perf(g_mem_bar);
	g_mem_detail = ui_label(g_win, 40, 376, W - 80, 20, "");
	ui_style(g_win, g_mem_detail, UI_TEXT_CAPTION | UI_TEXT_SECONDARY);
	perf(g_mem_detail);

	int sw = (W - 40 - 3 * 12) / 4;
	g_uptime  = stat_card(20, 420, sw, "Up time");
	g_procs   = stat_card(20 + (sw + 12), 420, sw, "Programs");
	g_screen  = stat_card(20 + 2 * (sw + 12), 420, sw, "Display");
	g_version = stat_card(20 + 3 * (sw + 12), 420, sw, "System");

	/* Processes */
	g_count = ui_label(g_win, 24, 70, 300, 22, "");
	ui_style(g_win, g_count, UI_TEXT_SECONDARY);
	proc(g_count);
	g_end = ui_button(g_win, W - 140, 64, 120, 32, "End task");
	ui_style(g_win, g_end, UI_STYLE_DANGER);
	ui_anchor(g_win, g_end, UI_ANCHOR_RIGHT | UI_ANCHOR_TOP);
	proc(g_end);
	c = ui_card(g_win, 20, 108, W - 40, H - 128);
	ui_anchor(g_win, c, UI_ANCHOR_ALL);
	proc(c);
	g_list = ui_list(g_win, 24, 112, W - 48, H - 136);
	ui_anchor(g_win, g_list, UI_ANCHOR_ALL);
	proc(g_list);

	show_page(0);

	ritos_event e;
	uint32_t next = rt_uptime_ms() + 1000;
	for (;;) {
		uint32_t now = rt_uptime_ms();
		int got = ui_wait(&e, now < next ? next - now : 1);
		if (rt_uptime_ms() >= next) {
			next = rt_uptime_ms() + 1000;
			if (g_page == 0) update_perf();
			else { update_perf(); update_processes(); }
		}
		if (!got) continue;
		if (e.type == RITOS_EVENT_CLOSE) break;
		if ((e.type == RITOS_EVENT_RESIZE || e.type == RITOS_EVENT_SETTINGS_CHANGED) && g_page == 0) graph(g_cpu_graph, g_cpu_hist, 0xFF0067C0u, 0x260067C0u);
		if (e.type == UI_EVENT_CHANGE && e.x == g_list)
			ui_enable(g_win, g_end, e.y >= 0 && e.y < g_info_n && g_info[e.y].pid > 1);
		if (e.type == UI_EVENT_CLICK) {
			if (e.x == g_tab_perf) show_page(0);
			else if (e.x == g_tab_proc) show_page(1);
			else if (e.x == g_end) {
				int i = ui_value(g_win, g_list);
				if (i >= 0 && i < g_info_n) {
					char text[96];
					rt_format(text, sizeof(text), "End %s? Unsaved work in it will be lost.", g_info[i].name);
					ui_dialog(g_win, "End task", text, "End task|Cancel");
				}
			}
		}
		if (e.type == UI_EVENT_DIALOG && e.x == 0) {
			int i = ui_value(g_win, g_list);
			if (i >= 0 && i < g_info_n) rt_end_process(g_info[i].pid);
			update_processes();
		}
	}
	return 0;
}
