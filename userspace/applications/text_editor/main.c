// SPDX-License-Identifier: GPL-2.0-only
/*
 * Text Editor - plain text files.
 *
 * Open and Save As use the system's file picker. Once a document has a
 * file, Save (Ctrl+S) writes to it again; Save As picks a new one.
 * Ctrl+N starts a new document, Ctrl+O opens one.
 */
#include <ritos.h>

#define W 780
#define H 540

#ifndef RITOS_USER_NAME
#define RITOS_USER_NAME "ramim"
#endif
#define DOCUMENTS "/users/" RITOS_USER_NAME "/documents/"

enum { AFTER_NOTHING, AFTER_NEW, AFTER_OPEN, AFTER_CLOSE };

static int  g_win, g_new, g_open, g_save, g_save_as, g_where, g_text, g_status, g_saved_label;
static char g_file[RITOS_PATH_MAX] = "";   /* "" until the document has a file */
static int  g_dirty = 0;
static int  g_length = 0;
static int  g_after = AFTER_NOTHING;       /* what to do once changes are dealt with */
static int  g_ask_dialog = -1;             /* "save the changes?" */
static int  g_open_request = -1, g_save_request = -1;

static const char* base_name(const char* path) {
	const char* b = strrchr(path, '/');
	return b ? b + 1 : path;
}

/* Folder of the current file, or Documents */
static void current_folder(char* out, int max) {
	if (!g_file[0]) { rt_copy(out, DOCUMENTS, (size_t)max); return; }
	rt_copy(out, g_file, (size_t)max);
	char* slash = strrchr(out, '/');
	if (slash) slash[1] = '\0';
}

static void update_title(void) {
	char title[160];
	rt_format(title, sizeof(title), "%s%s - Text Editor", g_dirty ? "• " : "",
	          g_file[0] ? base_name(g_file) : "Untitled");
	ui_set_text(g_win, 0, title);
	ui_set_text(g_win, g_where, g_file[0] ? g_file : "Not saved yet");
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

/* ── Files ────────────────────────────────────────────────────────────── */

static int write_to(const char* path) {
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
	g_length = length;
	set_dirty(0);
	ui_focus(g_win, g_text);
}

static void new_document(void) {
	ui_set_text(g_win, g_text, "");
	g_file[0] = '\0';
	g_length = 0;
	set_dirty(0);
	ui_focus(g_win, g_text);
}

static void save_as(void) {
	char folder[RITOS_PATH_MAX];
	current_folder(folder, sizeof(folder));
	g_save_request = ui_save_dialog(g_win, "Save As", folder, g_file[0] ? base_name(g_file) : "Untitled.txt");
}

/* Save to the document's file; a new document asks where first */
static void save(void) {
	if (g_file[0]) write_to(g_file);
	else save_as();
}

static void show_open_dialog(void) {
	char folder[RITOS_PATH_MAX];
	current_folder(folder, sizeof(folder));
	g_open_request = ui_open_dialog(g_win, "Open", folder);
}

/* What was asked for, now that unsaved changes are no longer in the way */
static void run_after(void) {
	int action = g_after;
	g_after = AFTER_NOTHING;
	if (action == AFTER_NEW) new_document();
	else if (action == AFTER_OPEN) show_open_dialog();
	else if (action == AFTER_CLOSE) rt_exit(0);
}

static void guarded(int action) {
	g_after = action;
	if (!g_dirty) { run_after(); return; }
	char text[256];
	rt_format(text, sizeof(text), "Do you want to save the changes to %s?",
	          g_file[0] ? base_name(g_file) : "Untitled");
	g_ask_dialog = ui_dialog(g_win, "Text Editor", text, "Save|Don't save|Cancel");
}

int main(void) {
	g_win = ui_window("Text Editor", W, H, UI_WINDOW_RESIZABLE);
	if (g_win < 0) return 1;

	g_new = ui_button(g_win, 12, 10, 68, 32, "New");
	g_open = ui_button(g_win, 84, 10, 72, 32, "Open");
	g_save = ui_button(g_win, 160, 10, 72, 32, "Save");
	g_save_as = ui_button(g_win, 236, 10, 88, 32, "Save as");
	ui_style(g_win, g_new, UI_STYLE_SUBTLE);
	ui_style(g_win, g_open, UI_STYLE_SUBTLE);
	ui_style(g_win, g_save, UI_STYLE_SUBTLE);
	ui_style(g_win, g_save_as, UI_STYLE_SUBTLE);
	g_where = ui_label(g_win, 340, 17, W - 352, 20, "");
	ui_style(g_win, g_where, UI_TEXT_SECONDARY | UI_TEXT_CAPTION | UI_ALIGN_RIGHT);
	ui_anchor(g_win, g_where, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_RIGHT);

	g_text = ui_textarea(g_win, 12, 52, W - 24, H - 92, "Start typing…");
	ui_anchor(g_win, g_text, UI_ANCHOR_ALL);

	g_status = ui_label(g_win, 16, H - 30, 300, 20, "");
	ui_style(g_win, g_status, UI_TEXT_CAPTION | UI_TEXT_SECONDARY);
	ui_anchor(g_win, g_status, UI_ANCHOR_LEFT | UI_ANCHOR_BOTTOM);
	g_saved_label = ui_label(g_win, W - 216, H - 30, 200, 20, "");
	ui_style(g_win, g_saved_label, UI_TEXT_CAPTION | UI_TEXT_SECONDARY | UI_ALIGN_RIGHT);
	ui_anchor(g_win, g_saved_label, UI_ANCHOR_RIGHT | UI_ANCHOR_BOTTOM);

	char argument[RITOS_PATH_MAX];
	if (rt_argument(argument, sizeof(argument)) && argument[0]) load(argument);
	else new_document();

	ritos_event e;
	while (ui_wait(&e, 0)) {
		switch (e.type) {
		case RITOS_EVENT_CLOSE:
			guarded(AFTER_CLOSE);
			break;
		case UI_EVENT_CHANGE:
			if (e.x == g_text) {
				g_length = e.y;
				if (!g_dirty) set_dirty(1); else update_status();
			}
			break;
		case UI_EVENT_CLICK:
			if (e.x == g_new) guarded(AFTER_NEW);
			else if (e.x == g_open) guarded(AFTER_OPEN);
			else if (e.x == g_save) save();
			else if (e.x == g_save_as) save_as();
			break;
		case RITOS_EVENT_KEY:
			if (e.key == RITOS_KEY_CTRL('s')) save();
			else if (e.key == RITOS_KEY_CTRL('n')) guarded(AFTER_NEW);
			else if (e.key == RITOS_KEY_CTRL('o')) guarded(AFTER_OPEN);
			break;
		case UI_EVENT_FILE: {
			char path[RITOS_PATH_MAX];
			int chosen = e.y && rt_file_dialog_result(e.x, path, sizeof(path)) > 0;
			if (e.x == g_save_request) {
				g_save_request = -1;
				if (chosen && write_to(path)) run_after();
				else g_after = AFTER_NOTHING;      /* not saved: stay */
			} else if (e.x == g_open_request) {
				g_open_request = -1;
				if (chosen) load(path);
			}
			ui_focus(g_win, g_text);
			break;
		}
		case UI_EVENT_DIALOG:
			if (e.y != g_ask_dialog) break;
			g_ask_dialog = -1;
			if (e.x == 0) {                          /* Save */
				if (g_file[0]) { if (write_to(g_file)) run_after(); else g_after = AFTER_NOTHING; }
				else save_as();                      /* continues on UI_EVENT_FILE */
			} else if (e.x == 1) {                   /* Don't save */
				g_dirty = 0;
				run_after();
			} else {                                 /* Cancel */
				g_after = AFTER_NOTHING;
			}
			break;
		}
	}
	return 0;
}
