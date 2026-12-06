// SPDX-License-Identifier: GPL-2.0-only
/*
 * Sketch - draw with the mouse. Shows how a program draws its own
 * graphics: a canvas control, pointer events and the gfx_* functions.
 *
 * Build:  make -C sdk APP=examples/sketch
 */
#include <ritos.h>

#define W 720
#define H 520

static const uint32_t g_colours[] = {
	0xFF1F2328u, 0xFF0067C0u, 0xFF0F9D58u, 0xFFF4B400u, 0xFFDB4437u, 0xFF8E44ADu
};
#define COLOURS ((int)(sizeof(g_colours) / sizeof(g_colours[0])))

static int g_win, g_canvas, g_clear, g_size_label;
static int g_swatches[COLOURS];
static uint32_t g_colour = 0xFF1F2328u;
static int g_size = 4;
static int g_drawing = 0, g_last_x, g_last_y;

static void clear_canvas(void) {
	if (!ui_canvas_begin(g_win, g_canvas)) return;
	gfx_clear(0xFFFFFFFFu);
	ui_canvas_end(g_win, g_canvas);
}

static void stroke(int x, int y) {
	if (!ui_canvas_begin(g_win, g_canvas)) return;
	gfx_line(g_last_x, g_last_y, x, y, g_size, g_colour);
	gfx_circle(x, y, g_size / 2, g_colour);
	ui_canvas_end(g_win, g_canvas);
	g_last_x = x;
	g_last_y = y;
}

static void show_size(void) {
	char text[32];
	rt_format(text, sizeof(text), "Brush %d px", g_size);
	ui_set_text(g_win, g_size_label, text);
}

int main(void) {
	g_win = ui_window("Sketch", W, H, UI_WINDOW_RESIZABLE);
	if (g_win < 0) return 1;

	for (int i = 0; i < COLOURS; i++) {
		g_swatches[i] = ui_button(g_win, 12 + i * 40, 10, 34, 32, "");
		ui_set(g_win, g_swatches[i], UI_PROP_COLOR, (int)g_colours[i]);
	}
	int smaller = ui_button(g_win, 268, 10, 34, 32, "−");
	int bigger = ui_button(g_win, 306, 10, 34, 32, "+");
	g_size_label = ui_label(g_win, 352, 16, 120, 22, "");
	ui_style(g_win, g_size_label, UI_TEXT_SECONDARY);
	g_clear = ui_button(g_win, W - 92, 10, 80, 32, "Clear");
	ui_anchor(g_win, g_clear, UI_ANCHOR_RIGHT | UI_ANCHOR_TOP);

	g_canvas = ui_canvas(g_win, 12, 52, W - 24, H - 64);
	ui_anchor(g_win, g_canvas, UI_ANCHOR_ALL);
	clear_canvas();
	show_size();

	ritos_event e;
	while (ui_wait(&e, 0)) {
		switch (e.type) {
		case RITOS_EVENT_CLOSE:
			return 0;
		case UI_EVENT_POINTER_DOWN:          /* key = canvas, x/y inside it */
			if (e.key == (uint32_t)g_canvas && (e.buttons & 1)) {
				g_drawing = 1;
				g_last_x = e.x; g_last_y = e.y;
				stroke(e.x, e.y);
			}
			break;
		case UI_EVENT_POINTER_MOVE:
			if (g_drawing && (e.buttons & 1)) stroke(e.x, e.y);
			break;
		case UI_EVENT_POINTER_UP:
			g_drawing = 0;
			break;
		case UI_EVENT_CLICK:
			if (e.x == g_clear) clear_canvas();
			else if (e.x == smaller && g_size > 1) { g_size--; show_size(); }
			else if (e.x == bigger && g_size < 40) { g_size++; show_size(); }
			for (int i = 0; i < COLOURS; i++) if (e.x == g_swatches[i]) g_colour = g_colours[i];
			break;
		}
	}
	return 0;
}
