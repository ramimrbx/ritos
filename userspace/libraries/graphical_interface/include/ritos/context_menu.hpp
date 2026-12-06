/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RITOS_CONTEXT_MENU_HPP
#define RITOS_CONTEXT_MENU_HPP

#include <rit/ritos_api.h>
#include <stdint.h>

/*
 * Pop-up menu for right clicks: a small window of its own on the popup
 * layer, drawn in the system style, that reports the item the user picks.
 * The owner forwards events for the menu window to handle_event().
 */

namespace ritos {

struct MenuItem {
	const char* label;      /* null = separator line */
	int         id;
	bool        enabled;
};

class ContextMenu {
public:
	static const int MAX_ITEMS = 16;

	/* Result values of handle_event besides an item id */
	static const int NOTHING = -1;   /* still open, nothing chosen */
	static const int CLOSED  = -2;   /* closed without a choice    */

	ContextMenu();

	/* Open at a screen point (kept on screen). Closes any previous menu. */
	bool open(const MenuItem* items, int count, int screen_x, int screen_y);
	void close();
	bool is_open() const { return m_window >= 0; }
	bool owns(int window_id) const { return m_window >= 0 && window_id == m_window; }

	/* Returns the chosen item id, NOTHING or CLOSED. The menu closes
	 * itself once something is chosen. */
	int handle_event(const ritos_event& ev);

private:
	MenuItem m_items[MAX_ITEMS];
	int      m_count;
	int      m_window;
	int      m_width, m_height;
	int      m_hover;

	void draw();
	int  item_at(int y) const;
	int  item_top(int index) const;
	void move_hover(int step);
};

} // namespace ritos

#endif
