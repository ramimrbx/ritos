// SPDX-License-Identifier: GPL-2.0-only
/*
 * Hello - the smallest complete RitOS program.
 *
 * Build:  make -C sdk APP=examples/hello
 * Run:    copy examples/hello/build/hello.rbx into RitOS and open it.
 */
#include <ritos.h>

int main(void) {
	int win = ui_window("Hello", 420, 260, 0);
	if (win < 0) return 1;

	int title = ui_label(win, 28, 24, 364, 32, "Hello, RitOS!");
	ui_style(win, title, UI_TEXT_TITLE);

	ui_label(win, 28, 64, 364, 40,
	         "Type your name and press the button.");

	int name = ui_textbox(win, 28, 110, 364, 34, "Your name");
	int greet = ui_button(win, 28, 164, 120, 34, "Say hello");
	ui_style(win, greet, UI_STYLE_ACCENT);
	int answer = ui_label(win, 164, 172, 228, 24, "");
	ui_style(win, answer, UI_TEXT_ACCENT);
	ui_focus(win, name);

	ritos_event e;
	while (ui_wait(&e, 0)) {
		if (e.type == RITOS_EVENT_CLOSE) break;
		if ((e.type == UI_EVENT_CLICK && e.x == greet) ||
		    (e.type == UI_EVENT_SUBMIT && e.x == name)) {
			char who[64], text[96];
			ui_get_text(win, name, who, sizeof(who));
			rt_format(text, sizeof(text), "Hello, %s!", who[0] ? who : "friend");
			ui_set_text(win, answer, text);
		}
	}
	return 0;
}
