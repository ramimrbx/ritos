// SPDX-License-Identifier: GPL-2.0-only
/*
 * File picker - the system's Open and Save dialog.
 *
 * Programs never start this themselves: they call ui_open_dialog or
 * ui_save_dialog and the system starts the picker for them, passing the
 * request as the program argument (lines: mode, request id, centre x,
 * centre y, title, folder, file name). The chosen path goes back to the
 * asking program through file_dialog_reply.
 */
#include <ritos.h>

#define W 780
#define H 500
#define NAV_W 190
#define NAME_SIZE 128
#define MAX_FILES 512
#define MAX_ENTRIES 256

#ifndef RITOS_USER_NAME
#define RITOS_USER_NAME "ramim"
#endif
#define HOME "/users/" RITOS_USER_NAME "/"
#define FOLDER_MARK ".folder"

typedef struct {
	char name[NAME_SIZE];
	int  folder;
	int  size;
} entry_t;

static const struct { const char* name; const char* path; int icon; } g_places[] = {
	{ "Home",      HOME,               UI_ICON_HOME },
	{ "Desktop",   HOME "desktop/",    UI_ICON_DESKTOP },
	{ "Documents", HOME "documents/",  UI_ICON_DOCUMENT },
	{ "Pictures",  HOME "pictures/",   UI_ICON_IMAGE },
	{ "Apps",      "/apps/",           UI_ICON_APP },
	{ "Disk",      "/volumes/disk/",   UI_ICON_DISK },
};
#define PLACES ((int)(sizeof(g_places) / sizeof(g_places[0])))

static int  g_save = 0, g_request = 0;
static int  g_win, g_nav, g_list, g_back, g_up, g_location, g_new_folder, g_name, g_ok, g_cancel;
static char g_dir[NAME_SIZE] = HOME "documents/";
static char g_history[16][NAME_SIZE];
static int  g_history_n = 0;
static entry_t g_entries[MAX_ENTRIES];
static int  g_count = 0;
static char* g_names;
static char g_pending[NAME_SIZE * 2];     /* waiting for "replace?" */
static int  g_replace_dialog = -1;
static int  g_answered = 0;

/* ── Answering ────────────────────────────────────────────────────────── */

static void answer(const char* path) {
	if (g_answered) return;
	g_answered = 1;
	ritos->file_dialog_reply(g_request, path ? path : "");
	rt_exit(0);
}

/* ── Folder contents ──────────────────────────────────────────────────── */

static int compare(const entry_t* a, const entry_t* b) {
	if (a->folder != b->folder) return b->folder - a->folder;
	const char* x = a->name; const char* y = b->name;
	while (*x && *y) {
		char cx = (*x >= 'A' && *x <= 'Z') ? (char)(*x + 32) : *x;
		char cy = (*y >= 'A' && *y <= 'Z') ? (char)(*y + 32) : *y;
		if (cx != cy) return cx - cy;
		x++; y++;
	}
	return (int)(unsigned char)*x - (int)(unsigned char)*y;
}

static int has_ext(const char* s, const char* ext) {
	size_t a = strlen(s), b = strlen(ext);
	if (a < b) return 0;
	for (size_t i = 0; i < b; i++) {
		char c = s[a - b + i];
		if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
		if (c != ext[i]) return 0;
	}
	return 1;
}

static int icon_for(const entry_t* e) {
	if (e->folder) return UI_ICON_FOLDER;
	if (has_ext(e->name, ".rbx")) return UI_ICON_APP;
	if (has_ext(e->name, ".bmp") || has_ext(e->name, ".rimg")) return UI_ICON_IMAGE;
	if (has_ext(e->name, ".txt") || has_ext(e->name, ".md")) return UI_ICON_DOCUMENT;
	return UI_ICON_FILE;
}

static void load_dir(void) {
	g_count = 0;
	int n = rt_file_list(g_dir, g_names, NAME_SIZE, MAX_FILES);
	size_t dl = strlen(g_dir);
	for (int i = 0; i < n && g_count < MAX_ENTRIES; i++) {
		const char* rest = g_names + i * NAME_SIZE + dl;
		const char* slash = strchr(rest, '/');
		entry_t e;
		memset(&e, 0, sizeof(e));
		if (slash) {
			int len = (int)(slash - rest);
			if (len <= 0 || len >= NAME_SIZE) continue;
			memcpy(e.name, rest, (size_t)len);
			e.folder = 1;
		} else {
			rt_copy(e.name, rest, sizeof(e.name));
			e.size = rt_file_size(g_names + i * NAME_SIZE);
		}
		if (e.name[0] == '.' || !e.name[0]) continue;     /* hidden */
		int dup = 0;
		for (int k = 0; k < g_count; k++)
			if (g_entries[k].folder == e.folder && !strcmp(g_entries[k].name, e.name)) { dup = 1; break; }
		if (dup) continue;
		int at = g_count++;
		while (at > 0 && compare(&e, &g_entries[at - 1]) < 0) { g_entries[at] = g_entries[at - 1]; at--; }
		g_entries[at] = e;
	}
}

static void show_dir(void) {
	load_dir();
	ui_list_clear(g_win, g_list);
	for (int i = 0; i < g_count; i++) {
		char detail[32];
		if (g_entries[i].folder) rt_copy(detail, "Folder", sizeof(detail));
		else if (g_entries[i].size >= 1024) rt_format(detail, sizeof(detail), "%d KB", (g_entries[i].size + 1023) / 1024);
		else rt_format(detail, sizeof(detail), "%d bytes", g_entries[i].size);
		ui_list_add(g_win, g_list, g_entries[i].name, detail, icon_for(&g_entries[i]));
	}
	ui_set_text(g_win, g_location, g_dir);
	int place = -1;
	for (int i = 0; i < PLACES; i++) if (!strcmp(g_dir, g_places[i].path)) place = i;
	ui_set_value(g_win, g_nav, place);
	ui_enable(g_win, g_back, g_history_n > 0);
	ui_enable(g_win, g_up, strcmp(g_dir, "/") != 0);
}

static void go(const char* dir, int remember) {
	if (remember && strcmp(dir, g_dir)) {
		if (g_history_n == 16) { memmove(g_history[0], g_history[1], sizeof(g_history[0]) * 15); g_history_n--; }
		rt_copy(g_history[g_history_n++], g_dir, NAME_SIZE);
	}
	rt_copy(g_dir, dir, sizeof(g_dir) - 1);
	size_t l = strlen(g_dir);
	if (l == 0 || g_dir[l - 1] != '/') { g_dir[l] = '/'; g_dir[l + 1] = '\0'; }
	show_dir();
}

static void go_up(void) {
	char parent[NAME_SIZE];
	rt_copy(parent, g_dir, sizeof(parent));
	size_t l = strlen(parent);
	if (l <= 1) return;
	parent[l - 1] = '\0';
	char* s = strrchr(parent, '/');
	if (s) s[1] = '\0';
	go(parent, 1);
}

static void new_folder(void) {
	char path[NAME_SIZE * 2], name[64];
	for (int n = 1; n < 100; n++) {
		if (n == 1) rt_copy(name, "New folder", sizeof(name));
		else rt_format(name, sizeof(name), "New folder %d", n);
		rt_format(path, sizeof(path), "%s%s/", g_dir, name);
		char probe[NAME_SIZE];
		if (rt_file_list(path, probe, sizeof(probe), 1) == 0) break;
	}
	strcat(path, FOLDER_MARK);
	if (!rt_file_write(path, "", 0)) {
		ui_dialog(g_win, "New folder", "A folder cannot be created here.", "OK");
		return;
	}
	show_dir();
	for (int i = 0; i < g_count; i++)
		if (g_entries[i].folder && !strcmp(g_entries[i].name, name)) ui_set_value(g_win, g_list, i);
}

/* ── Choosing ─────────────────────────────────────────────────────────── */

static void accept(void) {
	char name[NAME_SIZE];
	ui_get_text(g_win, g_name, name, sizeof(name));
	int sel = ui_value(g_win, g_list);

	/* A folder selected with an empty name box: go into it */
	if (!name[0] && sel >= 0 && sel < g_count && g_entries[sel].folder) {
		char dir[NAME_SIZE * 2];
		rt_format(dir, sizeof(dir), "%s%s/", g_dir, g_entries[sel].name);
		go(dir, 1);
		return;
	}
	if (!name[0]) {
		if (!g_save && sel >= 0 && sel < g_count) rt_copy(name, g_entries[sel].name, sizeof(name));
		else { ui_focus(g_win, g_name); return; }
	}

	char path[NAME_SIZE * 2];
	if (name[0] == '/') rt_copy(path, name, sizeof(path));
	else rt_format(path, sizeof(path), "%s%s", g_dir, name);

	/* A typed folder name: open the folder */
	char probe[NAME_SIZE], as_dir[NAME_SIZE * 2 + 2];
	rt_format(as_dir, sizeof(as_dir), "%s/", path);
	if (!rt_file_exists(path) && rt_file_list(as_dir, probe, sizeof(probe), 1) > 0) {
		ui_set_text(g_win, g_name, "");
		go(as_dir, 1);
		return;
	}

	if (g_save) {
		if (strchr(name, '/') && name[0] != '/') {
			ui_dialog(g_win, "Save", "A file name cannot contain the / character.", "OK");
			return;
		}
		if (rt_file_exists(path)) {
			char text[NAME_SIZE * 2 + 64];
			rt_format(text, sizeof(text), "%s already exists. Do you want to replace it?", name);
			rt_copy(g_pending, path, sizeof(g_pending));
			g_replace_dialog = ui_dialog(g_win, "Confirm Save As", text, "Replace|Cancel");
			return;
		}
		answer(path);
	} else {
		if (!rt_file_exists(path)) {
			ui_dialog(g_win, "Open", "That file cannot be found. Check the name and try again.", "OK");
			return;
		}
		answer(path);
	}
}

static void selection_changed(void) {
	int sel = ui_value(g_win, g_list);
	if (sel >= 0 && sel < g_count && !g_entries[sel].folder) ui_set_text(g_win, g_name, g_entries[sel].name);
}

/* ── Start ────────────────────────────────────────────────────────────── */

static char* next_line(char** p) {
	char* start = *p;
	char* nl = strchr(start, '\n');
	if (nl) { *nl = '\0'; *p = nl + 1; }
	else *p = start + strlen(start);
	return start;
}

int main(void) {
	char argument[256];
	if (!rt_argument(argument, sizeof(argument))) return 0;
	char* p = argument;
	char* mode   = next_line(&p);
	g_request    = rt_atoi(next_line(&p));
	int cx       = rt_atoi(next_line(&p));
	int cy       = rt_atoi(next_line(&p));
	char* title  = next_line(&p);
	char* folder = next_line(&p);
	char* name   = next_line(&p);
	g_save = !strcmp(mode, "save");
	if (folder[0] == '/') rt_copy(g_dir, folder, sizeof(g_dir) - 1);

	g_names = (char*)malloc(MAX_FILES * NAME_SIZE);
	g_win = ui_window(title[0] ? title : (g_save ? "Save As" : "Open"), W, H, UI_WINDOW_RESIZABLE);
	if (g_win < 0 || !g_names) { answer(0); return 1; }
	/* Centred over the window that asked */
	int x = cx - W / 2, y = cy - (H + 40) / 2;
	if (x < 0) x = 0;
	if (y < 0) y = 0;
	ritos->window_move(g_win, x, y);

	/* Toolbar */
	g_back = ui_button(g_win, 12, 10, 36, 32, "←");
	ui_style(g_win, g_back, UI_STYLE_SUBTLE);
	g_up = ui_button(g_win, 52, 10, 36, 32, "↑");
	ui_style(g_win, g_up, UI_STYLE_SUBTLE);
	g_location = ui_textbox(g_win, 96, 10, W - 96 - 136, 32, "Folder");
	ui_anchor(g_win, g_location, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_RIGHT);
	g_new_folder = ui_button(g_win, W - 128, 10, 116, 32, "New folder");
	ui_style(g_win, g_new_folder, UI_STYLE_SUBTLE);
	ui_anchor(g_win, g_new_folder, UI_ANCHOR_RIGHT | UI_ANCHOR_TOP);

	/* Places and files */
	g_nav = ui_list(g_win, 8, 52, NAV_W, H - 112);
	ui_style(g_win, g_nav, UI_STYLE_NAV);
	ui_anchor(g_win, g_nav, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_BOTTOM);
	for (int i = 0; i < PLACES; i++) ui_list_add(g_win, g_nav, g_places[i].name, 0, g_places[i].icon);
	int card = ui_card(g_win, NAV_W + 16, 52, W - NAV_W - 28, H - 112);
	ui_anchor(g_win, card, UI_ANCHOR_ALL);
	g_list = ui_list(g_win, NAV_W + 20, 56, W - NAV_W - 36, H - 120);
	ui_anchor(g_win, g_list, UI_ANCHOR_ALL);

	/* File name and the buttons */
	int by = H - 46;
	int l = ui_label(g_win, 16, by + 7, 90, 20, "File name");
	ui_anchor(g_win, l, UI_ANCHOR_LEFT | UI_ANCHOR_BOTTOM);
	g_name = ui_textbox(g_win, 106, by, W - 106 - 232, 34, g_save ? "Name of the file" : "Pick a file");
	ui_anchor(g_win, g_name, UI_ANCHOR_LEFT | UI_ANCHOR_RIGHT | UI_ANCHOR_BOTTOM);
	g_ok = ui_button(g_win, W - 216, by, 100, 34, g_save ? "Save" : "Open");
	ui_style(g_win, g_ok, UI_STYLE_ACCENT);
	g_cancel = ui_button(g_win, W - 108, by, 96, 34, "Cancel");
	ui_anchor(g_win, g_ok, UI_ANCHOR_RIGHT | UI_ANCHOR_BOTTOM);
	ui_anchor(g_win, g_cancel, UI_ANCHOR_RIGHT | UI_ANCHOR_BOTTOM);

	if (name[0]) ui_set_text(g_win, g_name, name);
	show_dir();
	ui_focus(g_win, g_name);

	ritos_event e;
	while (ui_wait(&e, 0)) {
		switch (e.type) {
		case RITOS_EVENT_CLOSE:
			answer(0);
			break;
		case RITOS_EVENT_KEY:
			if (e.key == RITOS_KEY_ESCAPE) answer(0);
			else if (e.key == '\b') go_up();
			break;
		case UI_EVENT_CHANGE:
			if (e.x == g_nav && e.y >= 0 && e.y < PLACES) go(g_places[e.y].path, 1);
			else if (e.x == g_list) selection_changed();
			break;
		case UI_EVENT_SUBMIT:
			if (e.x == g_list && e.y >= 0 && e.y < g_count) {
				if (g_entries[e.y].folder) {
					char dir[NAME_SIZE * 2];
					rt_format(dir, sizeof(dir), "%s%s/", g_dir, g_entries[e.y].name);
					go(dir, 1);
				} else {
					ui_set_text(g_win, g_name, g_entries[e.y].name);
					accept();
				}
			} else if (e.x == g_name) {
				accept();
			} else if (e.x == g_location) {
				char dir[NAME_SIZE];
				ui_get_text(g_win, g_location, dir, sizeof(dir));
				if (dir[0] == '/') go(dir, 1);
			}
			break;
		case UI_EVENT_CLICK:
			if (e.x == g_ok) accept();
			else if (e.x == g_cancel) answer(0);
			else if (e.x == g_back && g_history_n > 0) { g_history_n--; go(g_history[g_history_n], 0); }
			else if (e.x == g_up) go_up();
			else if (e.x == g_new_folder) new_folder();
			break;
		case UI_EVENT_DIALOG:
			if (e.y == g_replace_dialog) {
				g_replace_dialog = -1;
				if (e.x == 0) answer(g_pending);
			}
			break;
		}
	}
	answer(0);
	return 0;
}
