// SPDX-License-Identifier: GPL-2.0-only
#include <ritos/context_menu.hpp>
#include <ritos/fluent.hpp>
#include <stddef.h>

extern const RitOS_API* g_api;
extern "C" void* memset(void* buffer, int value, size_t size);

namespace ritos {

static const int ITEM_H      = 32;
static const int SEPARATOR_H = 9;
static const int PADDING     = 6;
static const int MIN_WIDTH   = 200;

ContextMenu::ContextMenu() : m_count(0), m_window(-1), m_width(0), m_height(0), m_hover(-1) {}

int ContextMenu::item_top(int index) const {
	int y = PADDING;
	for (int i = 0; i < index; i++) y += m_items[i].label ? ITEM_H : SEPARATOR_H;
	return y;
}

int ContextMenu::item_at(int y) const {
	int top = PADDING;
	for (int i = 0; i < m_count; i++) {
		int h = m_items[i].label ? ITEM_H : SEPARATOR_H;
		if (y >= top && y < top + h)
			return (m_items[i].label && m_items[i].enabled) ? i : -1;
		top += h;
	}
	return -1;
}

bool ContextMenu::open(const MenuItem* items, int count, int screen_x, int screen_y) {
	close();
	if (count > MAX_ITEMS) count = MAX_ITEMS;
	m_count = count;
	m_hover = -1;
	int widest = 0;
	for (int i = 0; i < count; i++) {
		m_items[i] = items[i];
		if (items[i].label) {
			int w = g_api->fb_text_width(items[i].label, RITOS_FONT_BODY);
			if (w > widest) widest = w;
		}
	}
	m_width = widest + 56;
	if (m_width < MIN_WIDTH) m_width = MIN_WIDTH;
	m_height = item_top(count) + PADDING;

	/* Keep the menu on screen: open up / to the left near the edges */
	int sw = g_api->fb_get_width(), sh = g_api->fb_get_height();
	int x = screen_x, y = screen_y;
	if (x + m_width > sw - 4)  x = screen_x - m_width;
	if (y + m_height > sh - 4) y = screen_y - m_height;
	if (x < 4) x = 4;
	if (y < 4) y = 4;

	ritos_window_spec spec;
	spec.x = x; spec.y = y; spec.width = m_width; spec.height = m_height;
	spec.layer = RITOS_LAYER_POPUP;
	spec.flags = RITOS_WINDOW_SHADOW;          /* drawn first, then shown */
	spec.title = "Menu";
	m_window = g_api->window_create(&spec);
	if (m_window < 0) return false;
	draw();
	g_api->window_set_state(m_window, RITOS_WINDOW_SHOW);
	return true;
}

void ContextMenu::close() {
	if (m_window >= 0) g_api->window_destroy(m_window);
	m_window = -1;
	m_hover = -1;
}

void ContextMenu::draw() {
	if (m_window < 0) return;
	ritos_window_info info;
	if (!g_api->window_info(m_window, &info)) return;
	g_api->window_begin_paint(m_window, 0, 0);
	g_api->fb_clear(0);

	fluent::sync_theme();
	fluent::rrect(0, 0, m_width, m_height, 8, fluent::POPUP_BG);
	fluent::stroke(0, 0, m_width, m_height, 8, fluent::POPUP_LINE);

	for (int i = 0; i < m_count; i++) {
		int top = item_top(i);
		if (!m_items[i].label) {
			g_api->fb_draw_hline_px(12, top + SEPARATOR_H / 2, m_width - 24, fluent::STROKE);
			continue;
		}
		if (i == m_hover)
			fluent::rrect(4, top, m_width - 8, ITEM_H, 5, fluent::HOVER);
		uint32_t colour = m_items[i].enabled ? fluent::TEXT : fluent::TEXT_DIS;
		int ty = top + (ITEM_H - fluent::font_h(fluent::FONT_BODY)) / 2;
		fluent::text(m_items[i].label, colour, 20, ty, fluent::FONT_BODY);
	}
	g_api->window_present(m_window, 0, 0, 0, 0);
}

void ContextMenu::move_hover(int step) {
	if (m_count == 0) return;
	int i = m_hover;
	for (int n = 0; n < m_count; n++) {
		i = (i + step + m_count) % m_count;
		if (i < 0) i = 0;
		if (m_items[i].label && m_items[i].enabled) { m_hover = i; draw(); return; }
	}
}

int ContextMenu::handle_event(const ritos_event& ev) {
	if (m_window < 0 || ev.window != m_window) return NOTHING;
	switch (ev.type) {
	case RITOS_EVENT_MOUSE_MOVE: {
		int h = item_at(ev.y);
		if (h != m_hover) { m_hover = h; draw(); }
		return NOTHING;
	}
	case RITOS_EVENT_MOUSE_LEAVE:
		if (m_hover != -1) { m_hover = -1; draw(); }
		return NOTHING;
	case RITOS_EVENT_MOUSE_UP: {
		int i = item_at(ev.y);
		if (i < 0) return NOTHING;
		int id = m_items[i].id;
		close();
		return id;
	}
	case RITOS_EVENT_KEY:
		if (ev.key == 27) { close(); return CLOSED; }
		if (ev.key == 0x1E) { move_hover(-1); return NOTHING; }   /* up   */
		if (ev.key == 0x1F) { move_hover(1);  return NOTHING; }   /* down */
		if (ev.key == '\n' && m_hover >= 0) {
			int id = m_items[m_hover].id;
			close();
			return id;
		}
		return NOTHING;
	case RITOS_EVENT_DISMISS:
		close();
		return CLOSED;
	}
	return NOTHING;
}

} // namespace ritos
