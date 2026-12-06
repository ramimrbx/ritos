// SPDX-License-Identifier: GPL-2.0-only
/*
 * Calendar - month view with a details pane for the chosen day.
 */
#include <ritos.h>

#define W 640
#define H 452
#define CELL_W 50
#define CELL_H 44
#define GRID_X 20
#define GRID_Y 104

static const char* g_months[12] = { "January", "February", "March", "April", "May", "June", "July",
                                    "August", "September", "October", "November", "December" };
static const char* g_days[7] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
static const char* g_short[7] = { "Su", "Mo", "Tu", "We", "Th", "Fr", "Sa" };

static int g_win, g_title, g_prev, g_next, g_today_button;
static int g_cells[42];
static int g_cell_day[42];            /* day of the shown month, 0 = other month */
static int g_big_day, g_weekday, g_month_year, g_relative, g_day_of_year;

static int g_year, g_month;           /* shown month (1..12) */
static int g_sel_year, g_sel_month, g_sel_day;
static int g_today_year, g_today_month, g_today_day;

static int leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

static int days_in(int y, int m) {
	static const int d[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	return m == 2 && leap(y) ? 29 : d[m - 1];
}

static int day_of_week(int y, int m, int d) {
	static const int t[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
	if (m < 3) y--;
	return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

/* Days since 1 January 1970 */
static int day_number(int y, int m, int d) {
	y -= m <= 2;
	int era = (y >= 0 ? y : y - 399) / 400;
	int yoe = y - era * 400;
	int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}

static void show_details(void) {
	char text[64];
	rt_format(text, sizeof(text), "%d", g_sel_day);
	ui_set_text(g_win, g_big_day, text);
	ui_set_text(g_win, g_weekday, g_days[day_of_week(g_sel_year, g_sel_month, g_sel_day)]);
	rt_format(text, sizeof(text), "%s %d", g_months[g_sel_month - 1], g_sel_year);
	ui_set_text(g_win, g_month_year, text);

	int diff = day_number(g_sel_year, g_sel_month, g_sel_day) -
	           day_number(g_today_year, g_today_month, g_today_day);
	if (diff == 0) rt_copy(text, "Today", sizeof(text));
	else if (diff == 1) rt_copy(text, "Tomorrow", sizeof(text));
	else if (diff == -1) rt_copy(text, "Yesterday", sizeof(text));
	else if (diff > 0) rt_format(text, sizeof(text), "In %d days", diff);
	else rt_format(text, sizeof(text), "%d days ago", -diff);
	ui_set_text(g_win, g_relative, text);

	int doy = day_number(g_sel_year, g_sel_month, g_sel_day) - day_number(g_sel_year, 1, 1) + 1;
	int week = (doy + day_of_week(g_sel_year, 1, 1) - 1) / 7 + 1;
	rt_format(text, sizeof(text), "Day %d of %d  •  Week %d", doy, leap(g_sel_year) ? 366 : 365, week);
	ui_set_text(g_win, g_day_of_year, text);
}

static void show_month(void) {
	char text[48];
	rt_format(text, sizeof(text), "%s %d", g_months[g_month - 1], g_year);
	ui_set_text(g_win, g_title, text);

	int first = day_of_week(g_year, g_month, 1);
	int count = days_in(g_year, g_month);
	int prev_count = days_in(g_month == 1 ? g_year - 1 : g_year, g_month == 1 ? 12 : g_month - 1);
	for (int i = 0; i < 42; i++) {
		int d = i - first + 1;
		int in_month = d >= 1 && d <= count;
		int shown = in_month ? d : (d < 1 ? prev_count + d : d - count);
		rt_format(text, sizeof(text), "%d", shown);
		ui_set_text(g_win, g_cells[i], text);
		g_cell_day[i] = in_month ? d : 0;

		int today = in_month && g_year == g_today_year && g_month == g_today_month && d == g_today_day;
		int chosen = in_month && g_year == g_sel_year && g_month == g_sel_month && d == g_sel_day;
		uint32_t style = today ? UI_STYLE_ACCENT : chosen ? 0 : UI_STYLE_SUBTLE;
		ui_style(g_win, g_cells[i], style | (today || chosen ? UI_TEXT_STRONG : 0));
		ui_enable(g_win, g_cells[i], in_month);
	}
	/* The sixth row only when the month needs it */
	int rows = (first + count + 6) / 7;
	for (int i = 35; i < 42; i++) ui_show(g_win, g_cells[i], rows == 6);
	show_details();
}

static void move_month(int delta) {
	g_month += delta;
	while (g_month < 1) { g_month += 12; g_year--; }
	while (g_month > 12) { g_month -= 12; g_year++; }
	show_month();
}

static void select_day(int y, int m, int d) {
	g_sel_year = y; g_sel_month = m; g_sel_day = d;
	if (y != g_year || m != g_month) { g_year = y; g_month = m; }
	show_month();
}

static void key(uint32_t k) {
	int y = g_sel_year, m = g_sel_month, d = g_sel_day;
	int step = 0;
	if (k == RITOS_KEY_LEFT) step = -1;
	else if (k == RITOS_KEY_RIGHT) step = 1;
	else if (k == RITOS_KEY_UP) step = -7;
	else if (k == RITOS_KEY_DOWN) step = 7;
	else if (k == RITOS_KEY_PAGE_UP) { move_month(-1); return; }
	else if (k == RITOS_KEY_PAGE_DOWN) { move_month(1); return; }
	else if (k == 't' || k == RITOS_KEY_HOME) { select_day(g_today_year, g_today_month, g_today_day); return; }
	if (!step) return;
	d += step;
	while (d < 1) { m--; if (m < 1) { m = 12; y--; } d += days_in(y, m); }
	while (d > days_in(y, m)) { d -= days_in(y, m); m++; if (m > 12) { m = 1; y++; } }
	select_day(y, m, d);
}

int main(void) {
	g_win = ui_window("Calendar", W, H, 0);
	if (g_win < 0) return 1;
	rt_date(&g_today_year, &g_today_month, &g_today_day);
	if (g_today_month < 1 || g_today_month > 12) { g_today_year = 2026; g_today_month = 1; g_today_day = 1; }
	g_year = g_sel_year = g_today_year;
	g_month = g_sel_month = g_today_month;
	g_sel_day = g_today_day;

	int grid_w = 7 * CELL_W;
	g_title = ui_label(g_win, GRID_X + 4, 22, 220, 32, "");
	ui_style(g_win, g_title, UI_TEXT_TITLE);
	g_today_button = ui_button(g_win, GRID_X + grid_w - 160, 22, 72, 32, "Today");
	g_prev = ui_button(g_win, GRID_X + grid_w - 80, 22, 36, 32, "↑");
	g_next = ui_button(g_win, GRID_X + grid_w - 40, 22, 36, 32, "↓");
	ui_style(g_win, g_prev, UI_STYLE_SUBTLE);
	ui_style(g_win, g_next, UI_STYLE_SUBTLE);

	for (int c = 0; c < 7; c++) {
		int l = ui_label(g_win, GRID_X + c * CELL_W, 74, CELL_W, 20, g_short[c]);
		ui_style(g_win, l, UI_TEXT_CAPTION | UI_TEXT_SECONDARY | UI_ALIGN_CENTER);
	}
	for (int i = 0; i < 42; i++)
		g_cells[i] = ui_button(g_win, GRID_X + (i % 7) * CELL_W + 3, GRID_Y + (i / 7) * CELL_H + 2,
		                       CELL_W - 6, CELL_H - 4, "");

	/* Details pane */
	int px = GRID_X + grid_w + 20, pw = W - px - 20;
	ui_card(g_win, px, 22, pw, H - 44);
	g_big_day = ui_label(g_win, px + 24, 44, pw - 48, 66, "");
	ui_style(g_win, g_big_day, UI_TEXT_DISPLAY | UI_TEXT_ACCENT);
	g_weekday = ui_label(g_win, px + 24, 118, pw - 48, 26, "");
	ui_style(g_win, g_weekday, UI_TEXT_SUBTITLE);
	g_month_year = ui_label(g_win, px + 24, 146, pw - 48, 22, "");
	ui_style(g_win, g_month_year, UI_TEXT_SECONDARY);
	ui_separator(g_win, px + 24, 186, pw - 48, 1);
	g_relative = ui_label(g_win, px + 24, 202, pw - 48, 22, "");
	ui_style(g_win, g_relative, UI_TEXT_STRONG);
	g_day_of_year = ui_label(g_win, px + 24, 228, pw - 48, 40, "");
	ui_style(g_win, g_day_of_year, UI_TEXT_SMALL | UI_TEXT_SECONDARY | UI_TEXT_WRAP);
	int hint = ui_label(g_win, px + 24, H - 92, pw - 48, 48,
	                    "Arrow keys move the day, Page Up/Down the month, T returns to today.");
	ui_style(g_win, hint, UI_TEXT_CAPTION | UI_TEXT_SECONDARY | UI_TEXT_WRAP);

	show_month();

	ritos_event e;
	for (;;) {
		int got = ui_wait(&e, 60000);
		/* Midnight passed: move "today" along */
		int y, m, d;
		rt_date(&y, &m, &d);
		if (d != g_today_day || m != g_today_month) {
			g_today_year = y; g_today_month = m; g_today_day = d;
			show_month();
		}
		if (!got) continue;
		if (e.type == RITOS_EVENT_CLOSE) break;
		if (e.type == RITOS_EVENT_KEY) key(e.key);
		if (e.type == RITOS_EVENT_MOUSE_WHEEL) move_month((int)e.key > 0 ? 1 : -1);
		if (e.type != UI_EVENT_CLICK) continue;
		if (e.x == g_prev) move_month(-1);
		else if (e.x == g_next) move_month(1);
		else if (e.x == g_today_button) select_day(g_today_year, g_today_month, g_today_day);
		else
			for (int i = 0; i < 42; i++)
				if (e.x == g_cells[i] && g_cell_day[i]) select_day(g_year, g_month, g_cell_day[i]);
	}
	return 0;
}
