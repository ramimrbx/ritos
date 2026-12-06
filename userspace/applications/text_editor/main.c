/*
 * Text Editor - plain text files.
 *
 * Opens the file it was started with (File Manager passes it), Ctrl+S
 * saves, Ctrl+N starts a new document, Ctrl+O opens the path in the
 * location box.
 */
#include <ritos.h>

#define W 780
#define H 540

#ifndef RITOS_USER_NAME
#define RITOS_USER_NAME "ramim"
#endif
#define DOCUMENTS "/users/" RITOS_USER_NAME "/documents/"

static int g_win, g_new, g_open, g_save, g_path, g_text, g_status, g_saved_label;
static char g_file[200] = "";        /* "" until the document has a file */
static int  g_dirty = 0;
static int  g_length = 0;
static int  g_after_save = 0;        /* 1 new, 2 open, 3 close */

static const char* base_name(const char* path) {
	const char* b = strrchr(path, '/');
	return b ? b + 1 : path;
}

static void update_title(void) {
	char title[96];
	rt_format(title, sizeof(title), "%s%s - Text Editor", g_dirty ? "• " : "",
	          g_file[0] ? base_name(g_file) : "Untitled");
	ui_set_text(g_win, 0, title);
}

static void update_status(void) {
	char text[64];
	rt_format(text, sizeof(text), "%d characters", g_length);
	ui_set_text(g_win, g_status, text);
	ui_set_text(g_win, g_saved_label, g_dirty ? "Not saved" : (g_file[0] ? "Saved" : ""));
}

static void set_dirty(int dirty) {
	g_dirty = dirty;
	update_title();
	update_status();
}

static int save(void) {
	char path[200];
	ui_get_text(g_win, g_path, path, sizeof(path));
	if (!path[0]) {
		/* A new document gets a free name in Documents */
		for (int n = 1; n < 1000; n++) {
			char candidate[200];
			if (n == 1) rt_format(candidate, sizeof(candidate), "%sUntitled.txt", DOCUMENTS);
			else rt_format(candidate, sizeof(candidate), "%sUntitled %d.txt", DOCUMENTS, n);
			if (!rt_file_exists(candidate)) { rt_copy(path, candidate, sizeof(path)); break; }
		}
		ui_set_text(g_win, g_path, path);
	}
	/* A bare name goes into Documents */
	if (path[0] != '/') {
		char full[200];
		rt_format(full, sizeof(full), "%s%s", DOCUMENTS, path);
		rt_copy(path, full, sizeof(path));
		ui_set_text(g_win, g_path, path);
	}
	int length = ui_get(g_win, g_text, UI_PROP_COUNT);
	char* data = (char*)malloc((size_t)length + 1);
	if (!data) return 0;
	ui_get_text(g_win, g_text, data, length + 1);
	int ok = rt_file_write(path, data, length);
	free(data);
	if (!ok) {
		ui_dialog(g_win, "Save", "The file could not be saved.", "OK");
		return 0;
	}
	rt_copy(g_file, path, sizeof(g_file));
	set_dirty(0);
	return 1;
}

static void load(const char* path) {
	int length = 0;
	char* data = rt_file_load(path, &length);
	if (!data) {
		char text[256];
		rt_format(text, sizeof(text), "%s could not be opened.", path);
		ui_dialog(g_win, "Open", text, "OK");
		return;
	}
	ui_set_text(g_win, g_text, data);
	free(data);
	rt_copy(g_file, path, sizeof(g_file));
	ui_set_text(g_win, g_path, path);
	g_length = length;
	set_dirty(0);
	ui_focus(g_win, g_text);
}

static void new_document(void) {
	ui_set_text(g_win, g_text, "");
	ui_set_text(g_win, g_path, "");
	g_file[0] = '\0';
	g_length = 0;
	set_dirty(0);
	ui_focus(g_win, g_text);
}

static void open_from_box(void) {
	char path[200];
	ui_get_text(g_win, g_path, path, sizeof(path));
	if (!path[0]) {
		ui_dialog(g_win, "Open", "Type the path of a file in the location box, then press Open.", "OK");
		ui_focus(g_win, g_path);
		return;
	}
	if (path[0] != '/') {
		char full[200];
		rt_format(full, sizeof(full), "%s%s", DOCUMENTS, path);
		rt_copy(path, full, sizeof(path));
	}
	load(path);
}

/* Unsaved changes: ask first, then do what was asked */
static void guarded(int action) {
	if (!g_dirty) {
		if (action == 1) new_document();
		else if (action == 2) open_from_box();
		else rt_exit(0);
		return;
	}
	g_after_save = action;
	char text[256];
	rt_format(text, sizeof(text), "Save the changes to %s?", g_file[0] ? base_name(g_file) : "Untitled");
	ui_dialog(g_win, "Text Editor", text, "Save|Don't save|Cancel");
}

int main(void) {
	g_win = ui_window("Text Editor", W, H, UI_WINDOW_RESIZABLE);
	if (g_win < 0) return 1;

	g_new = ui_button(g_win, 12, 10, 72, 32, "New");
	ui_style(g_win, g_new, UI_STYLE_SUBTLE);
	g_open = ui_button(g_win, 88, 10, 72, 32, "Open");
	ui_style(g_win, g_open, UI_STYLE_SUBTLE);
	g_save = ui_button(g_win, 164, 10, 80, 32, "Save");
	ui_style(g_win, g_save, UI_STYLE_ACCENT);
	g_path = ui_textbox(g_win, 256, 10, W - 268, 32, "File name or path, e.g. notes.txt");
	ui_anchor(g_win, g_path, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_RIGHT);

	g_text = ui_textarea(g_win, 12, 52, W - 24, H - 92, "Start typing…");
	ui_anchor(g_win, g_text, UI_ANCHOR_ALL);

	g_status = ui_label(g_win, 16, H - 30, 300, 20, "");
	ui_style(g_win, g_status, UI_TEXT_CAPTION | UI_TEXT_SECONDARY);
	ui_anchor(g_win, g_status, UI_ANCHOR_LEFT | UI_ANCHOR_BOTTOM);
	g_saved_label = ui_label(g_win, W - 216, H - 30, 200, 20, "");
	ui_style(g_win, g_saved_label, UI_TEXT_CAPTION | UI_TEXT_SECONDARY | UI_ALIGN_RIGHT);
	ui_anchor(g_win, g_saved_label, UI_ANCHOR_RIGHT | UI_ANCHOR_BOTTOM);

	char argument[200];
	if (rt_argument(argument, sizeof(argument)) && argument[0]) load(argument);
	else new_document();

	ritos_event e;
	while (ui_wait(&e, 0)) {
		switch (e.type) {
		case RITOS_EVENT_CLOSE:
			guarded(3);
			break;
		case UI_EVENT_CHANGE:
			if (e.x == g_text) {
				g_length = e.y;
				if (!g_dirty) set_dirty(1); else update_status();
			}
			break;
		case UI_EVENT_SUBMIT:
			if (e.x == g_path) open_from_box();
			break;
		case UI_EVENT_CLICK:
			if (e.x == g_new) guarded(1);
			else if (e.x == g_open) guarded(2);
			else if (e.x == g_save) save();
			break;
		case RITOS_EVENT_KEY:
			if (e.key == RITOS_KEY_CTRL('s')) save();
			else if (e.key == RITOS_KEY_CTRL('n')) guarded(1);
			else if (e.key == RITOS_KEY_CTRL('o')) guarded(2);
			break;
		case UI_EVENT_DIALOG:
			if (!g_after_save) break;
			{
				int action = g_after_save;
				g_after_save = 0;
				if (e.x == 0 && !save()) break;          /* Save (failed: stay) */
				if (e.x == 0 || e.x == 1) {               /* saved, or Don't save */
					g_dirty = 0;
					if (action == 1) new_document();
					else if (action == 2) open_from_box();
					else return 0;
				}
			}
			break;
		}
	}
	return 0;
}
