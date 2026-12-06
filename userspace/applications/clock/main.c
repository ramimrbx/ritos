// SPDX-License-Identifier: GPL-2.0-only
/*
 * Clock - analog and digital clock, stopwatch and timer.
 */
#include <ritos.h>

#define W 440
#define H 520
#define FACE 236

/* sin(i * 6 degrees) * 1024 */
static const int g_sin[60] = {
	0,107,213,316,416,512,602,685,761,828,887,935,974,1002,1018,1024,1018,1002,974,935,
	887,828,761,685,602,512,416,316,213,107,0,-107,-213,-316,-416,-512,-602,-685,-761,-828,
	-887,-935,-974,-1002,-1018,-1024,-1018,-1002,-974,-935,-887,-828,-761,-685,-602,-512,-416,-316,-213,-107
};

static const char* g_days[7] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
static const char* g_months[12] = { "January", "February", "March", "April", "May", "June", "July",
                                    "August", "September", "October", "November", "December" };

enum { PAGE_CLOCK, PAGE_STOPWATCH, PAGE_TIMER, PAGES };

static int g_win;
static int g_tabs[PAGES];
static int g_page = PAGE_CLOCK;

/* Clock page */
static int g_face, g_time, g_date;
static int g_last_second = -1;

/* Stopwatch page */
static int g_sw_time, g_sw_start, g_sw_lap, g_sw_reset, g_sw_laps;
static int g_sw_running = 0;
static uint32_t g_sw_base = 0, g_sw_elapsed = 0, g_sw_last_lap = 0;
static int g_sw_lap_count = 0;

/* Timer page */
static int g_tm_time, g_tm_minus, g_tm_plus, g_tm_start, g_tm_reset, g_tm_progress, g_tm_hint;
static int g_tm_running = 0;
static uint32_t g_tm_total = 5 * 60 * 1000, g_tm_left = 5 * 60 * 1000, g_tm_base = 0;

/* Controls of each page, for showing and hiding */
static int g_page_controls[PAGES][8];
static int g_page_count[PAGES];

static void add(int page, int id) { g_page_controls[page][g_page_count[page]++] = id; }

static int day_of_week(int y, int m, int d) {
	static const int t[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
	if (m < 3) y--;
	return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

/* ── Clock ────────────────────────────────────────────────────────────── */

static void hand(int cx, int cy, int step, int length, int tail, int width, uint32_t colour) {
	int s = g_sin[step % 60], c = g_sin[(step + 15) % 60];
	int x1 = cx + s * length / 1024, y1 = cy - c * length / 1024;
	int x0 = cx - s * tail / 1024,   y0 = cy + c * tail / 1024;
	gfx_line(x0, y0, x1, y1, width, colour);
}

static void draw_face(int h, int m, int s) {
	if (!ui_canvas_begin(g_win, g_face)) return;
	int c = FACE / 2, r = FACE / 2 - 4;
	int dark = rt_dark_mode();
	uint32_t ink = dark ? 0xFFF2F2F2u : 0xFF202124u;
	uint32_t accent = dark ? 0xFF4CC2FFu : 0xFF0067C0u;
	gfx_clear(0);
	gfx_circle(c, c + 3, r + 2, dark ? 0x40000000u : 0x14000000u);   /* soft shadow */
	gfx_circle(c, c, r + 1, dark ? 0x26FFFFFFu : 0x1F000000u);
	gfx_circle(c, c, r, dark ? 0xFF2B2B2Bu : 0xFFFFFFFFu);
	for (int i = 0; i < 60; i++) {
		int big = i % 5 == 0;
		int outer = r - 10, inner = r - (big ? 24 : 16);
		int x0 = c + g_sin[i] * inner / 1024, y0 = c - g_sin[(i + 15) % 60] * inner / 1024;
		int x1 = c + g_sin[i] * outer / 1024, y1 = c - g_sin[(i + 15) % 60] * outer / 1024;
		gfx_line(x0, y0, x1, y1, big ? 3 : 1, big ? ink : (dark ? 0x66FFFFFFu : 0x59000000u));
	}
	hand(c, c, (h % 12) * 5 + m / 12, r * 52 / 100, 12, 6, ink);
	hand(c, c, m, r * 74 / 100, 14, 4, ink);
	hand(c, c, s, r * 82 / 100, 22, 2, accent);
	gfx_circle(c, c, 7, accent);
	gfx_circle(c, c, 3, dark ? 0xFF2B2B2Bu : 0xFFFFFFFFu);
	ui_canvas_end(g_win, g_face);
}

static void tick_clock(void) {
	int h, m, s, y, mo, d;
	rt_time(&h, &m, &s);
	if (s == g_last_second) return;
	g_last_second = s;
	rt_date(&y, &mo, &d);
	char text[64];
	rt_format(text, sizeof(text), "%02d:%02d:%02d", h, m, s);
	ui_set_text(g_win, g_time, text);
	if (mo < 1 || mo > 12) mo = 1;
	rt_format(text, sizeof(text), "%s, %d %s %d", g_days[day_of_week(y, mo, d)], d, g_months[mo - 1], y);
	ui_set_text(g_win, g_date, text);
	if (g_page == PAGE_CLOCK) draw_face(h, m, s);
}

/* ── Stopwatch ────────────────────────────────────────────────────────── */

static void format_ms(uint32_t ms, char* out, int size) {
	uint32_t cs = (ms / 10) % 100, sec = (ms / 1000) % 60, min = ms / 60000;
	if (min >= 60) rt_format(out, size, "%u:%02u:%02u.%02u", min / 60, min % 60, sec, cs);
	else rt_format(out, size, "%02u:%02u.%02u", min, sec, cs);
}

static uint32_t sw_now(void) {
	return g_sw_elapsed + (g_sw_running ? rt_uptime_ms() - g_sw_base : 0);
}

static void sw_show(void) {
	char text[32];
	format_ms(sw_now(), text, sizeof(text));
	ui_set_text(g_win, g_sw_time, text);
}

static void sw_buttons(void) {
	ui_set_text(g_win, g_sw_start, g_sw_running ? "Stop" : (sw_now() ? "Resume" : "Start"));
	ui_enable(g_win, g_sw_lap, g_sw_running);
	ui_enable(g_win, g_sw_reset, !g_sw_running && sw_now() > 0);
}

static void sw_toggle(void) {
	if (g_sw_running) { g_sw_elapsed += rt_uptime_ms() - g_sw_base; g_sw_running = 0; }
	else { g_sw_base = rt_uptime_ms(); g_sw_running = 1; }
	sw_buttons();
	sw_show();
}

static void sw_lap(void) {
	uint32_t now = sw_now();
	char total[32], split[32], row[48];
	format_ms(now, total, sizeof(total));
	format_ms(now - g_sw_last_lap, split, sizeof(split));
	g_sw_last_lap = now;
	rt_format(row, sizeof(row), "Lap %d   %s", ++g_sw_lap_count, split);
	ui_list_add(g_win, g_sw_laps, row, total, 0);
	ui_set_value(g_win, g_sw_laps, g_sw_lap_count - 1);
}

static void sw_reset(void) {
	g_sw_running = 0; g_sw_elapsed = 0; g_sw_last_lap = 0; g_sw_lap_count = 0;
	ui_list_clear(g_win, g_sw_laps);
	sw_buttons();
	sw_show();
}

/* ── Timer ────────────────────────────────────────────────────────────── */

static uint32_t tm_left(void) {
	if (!g_tm_running) return g_tm_left;
	uint32_t gone = rt_uptime_ms() - g_tm_base;
	return gone >= g_tm_left ? 0 : g_tm_left - gone;
}

static void tm_show(void) {
	uint32_t left = tm_left();
	uint32_t s = (left + 999) / 1000;
	char text[32];
	if (s >= 3600) rt_format(text, sizeof(text), "%u:%02u:%02u", s / 3600, (s / 60) % 60, s % 60);
	else rt_format(text, sizeof(text), "%02u:%02u", s / 60, s % 60);
	ui_set_text(g_win, g_tm_time, text);
	ui_set(g_win, g_tm_progress, UI_PROP_MAX, (int)(g_tm_total / 100));
	ui_set_value(g_win, g_tm_progress, (int)((g_tm_total - left) / 100));
	ui_set_text(g_win, g_tm_start, g_tm_running ? "Pause" : (left < g_tm_total ? "Resume" : "Start"));
	ui_enable(g_win, g_tm_minus, !g_tm_running);
	ui_enable(g_win, g_tm_plus, !g_tm_running);
	ui_enable(g_win, g_tm_reset, left != g_tm_total || g_tm_running);
}

static void tm_toggle(void) {
	if (g_tm_running) { g_tm_left = tm_left(); g_tm_running = 0; }
	else if (g_tm_left > 0) { g_tm_base = rt_uptime_ms(); g_tm_running = 1; }
	tm_show();
}

static void tm_adjust(int minutes) {
	int total = (int)(g_tm_total / 60000) + minutes;
	if (total < 1) total = 1;
	if (total > 180) total = 180;
	g_tm_total = g_tm_left = (uint32_t)total * 60000u;
	tm_show();
}

static void tm_reset(void) {
	g_tm_running = 0;
	g_tm_left = g_tm_total;
	tm_show();
}

static void tm_tick(void) {
	if (!g_tm_running) return;
	if (tm_left() == 0) {
		g_tm_running = 0;
		g_tm_left = g_tm_total;
		tm_show();
		ui_window_state(g_win, RITOS_WINDOW_ACTIVATE);
		ui_dialog(g_win, "Timer", "Time's up!", "OK");
		return;
	}
	tm_show();
}

/* ── Pages ────────────────────────────────────────────────────────────── */

static void show_page(int page) {
	g_page = page;
	for (int p = 0; p < PAGES; p++) {
		ui_style(g_win, g_tabs[p], p == page ? UI_STYLE_ACCENT : UI_STYLE_SUBTLE);
		for (int i = 0; i < g_page_count[p]; i++) ui_show(g_win, g_page_controls[p][i], p == page);
	}
	if (page == PAGE_CLOCK) { g_last_second = -1; tick_clock(); }
}

static int centered(int width) { return (W - width) / 2; }

int main(void) {
	g_win = ui_window("Clock", W, H, 0);
	if (g_win < 0) return 1;

	const char* names[PAGES] = { "Clock", "Stopwatch", "Timer" };
	int tw = 112;
	for (int p = 0; p < PAGES; p++)
		g_tabs[p] = ui_button(g_win, centered(PAGES * tw + 8) + p * (tw + 4), 16, tw, 32, names[p]);
	ui_separator(g_win, 20, 62, W - 40, 1);

	/* Clock */
	g_face = ui_canvas(g_win, centered(FACE), 84, FACE, FACE);
	add(PAGE_CLOCK, g_face);
	g_time = ui_label(g_win, 20, 340, W - 40, 64, "");
	ui_style(g_win, g_time, UI_TEXT_DISPLAY | UI_ALIGN_CENTER);
	add(PAGE_CLOCK, g_time);
	g_date = ui_label(g_win, 20, 412, W - 40, 24, "");
	ui_style(g_win, g_date, UI_TEXT_SUBTITLE | UI_TEXT_SECONDARY | UI_ALIGN_CENTER);
	add(PAGE_CLOCK, g_date);

	/* Stopwatch */
	g_sw_time = ui_label(g_win, 20, 96, W - 40, 70, "00:00.00");
	ui_style(g_win, g_sw_time, UI_TEXT_DISPLAY | UI_ALIGN_CENTER);
	add(PAGE_STOPWATCH, g_sw_time);
	g_sw_reset = ui_button(g_win, centered(3 * 112 + 16), 190, 112, 36, "Reset");
	g_sw_start = ui_button(g_win, centered(3 * 112 + 16) + 120, 190, 112, 36, "Start");
	ui_style(g_win, g_sw_start, UI_STYLE_ACCENT);
	g_sw_lap = ui_button(g_win, centered(3 * 112 + 16) + 240, 190, 112, 36, "Lap");
	add(PAGE_STOPWATCH, g_sw_reset); add(PAGE_STOPWATCH, g_sw_start); add(PAGE_STOPWATCH, g_sw_lap);
	g_sw_laps = ui_list(g_win, 28, 250, W - 56, H - 270);
	add(PAGE_STOPWATCH, g_sw_laps);

	/* Timer */
	g_tm_time = ui_label(g_win, 20, 110, W - 40, 70, "");
	ui_style(g_win, g_tm_time, UI_TEXT_DISPLAY | UI_ALIGN_CENTER);
	add(PAGE_TIMER, g_tm_time);
	g_tm_progress = ui_progress(g_win, 60, 200, W - 120, 8);
	add(PAGE_TIMER, g_tm_progress);
	g_tm_minus = ui_button(g_win, centered(2 * 96 + 8), 236, 96, 34, "− 1 min");
	g_tm_plus = ui_button(g_win, centered(2 * 96 + 8) + 104, 236, 96, 34, "+ 1 min");
	add(PAGE_TIMER, g_tm_minus); add(PAGE_TIMER, g_tm_plus);
	g_tm_reset = ui_button(g_win, centered(2 * 120 + 8), 300, 120, 36, "Reset");
	g_tm_start = ui_button(g_win, centered(2 * 120 + 8) + 128, 300, 120, 36, "Start");
	ui_style(g_win, g_tm_start, UI_STYLE_ACCENT);
	add(PAGE_TIMER, g_tm_reset); add(PAGE_TIMER, g_tm_start);
	g_tm_hint = ui_label(g_win, 40, 360, W - 80, 48, "Set the time, press Start, and RitOS lets you know when it is up.");
	ui_style(g_win, g_tm_hint, UI_TEXT_SECONDARY | UI_ALIGN_CENTER | UI_TEXT_WRAP);
	add(PAGE_TIMER, g_tm_hint);

	sw_buttons();
	tm_show();
	show_page(PAGE_CLOCK);

	ritos_event e;
	for (;;) {
		uint32_t wait = (g_sw_running && g_page == PAGE_STOPWATCH) ? 40 : (g_tm_running ? 200 : 250);
		int got = ui_wait(&e, wait);
		if (got) {
			if (e.type == RITOS_EVENT_CLOSE) break;
			if (e.type == RITOS_EVENT_SETTINGS_CHANGED) g_last_second = -1;   /* redraw the face */
			if (e.type == UI_EVENT_CLICK) {
				for (int p = 0; p < PAGES; p++) if (e.x == g_tabs[p]) show_page(p);
				if (e.x == g_sw_start) sw_toggle();
				else if (e.x == g_sw_lap) sw_lap();
				else if (e.x == g_sw_reset) sw_reset();
				else if (e.x == g_tm_start) tm_toggle();
				else if (e.x == g_tm_reset) tm_reset();
				else if (e.x == g_tm_minus) tm_adjust(-1);
				else if (e.x == g_tm_plus) tm_adjust(1);
			}
			if (e.type == RITOS_EVENT_KEY && e.key == ' ' && g_page == PAGE_STOPWATCH) sw_toggle();
		}
		tick_clock();
		if (g_sw_running && g_page == PAGE_STOPWATCH) sw_show();
		tm_tick();
	}
	return 0;
}
