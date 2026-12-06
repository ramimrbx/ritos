// SPDX-License-Identifier: GPL-2.0-only
/*
 * File Manager - browse, open, create, rename and delete files.
 *
 * The file system keeps full paths; folders are the paths' prefixes, so a
 * new folder is made by keeping an empty ".folder" file inside it.
 *
 * Deleting moves things into the Recycle Bin (a hidden folder in the
 * user's home). For each item there, a small file in its ".info" folder
 * remembers where it came from, so it can be put back. Names starting
 * with a dot are hidden.
 */
#include <ritos.h>

#define W 900
#define H 560
#define NAV_W 200
#define MAX_FILES 512
#define NAME_SIZE 128
#define MAX_ENTRIES 256

#ifndef RITOS_USER_NAME
#define RITOS_USER_NAME "ramim"
#endif
#define HOME "/users/" RITOS_USER_NAME "/"
#define FOLDER_MARK ".folder"
#define RECYCLE HOME ".recycle/"
#define RECYCLE_INFO RECYCLE ".info/"

typedef struct {
	char name[NAME_SIZE];
	int  folder;
	int  size;
} entry_t;

static const struct { const char* name; const char* path; int icon; } g_places[] = {
	{ "Home",      HOME,                 UI_ICON_HOME },
	{ "Desktop",   HOME "desktop/",      UI_ICON_DESKTOP },
	{ "Documents", HOME "documents/",    UI_ICON_DOCUMENT },
	{ "Pictures",  HOME "pictures/",     UI_ICON_IMAGE },
	{ "Apps",      "/apps/",             UI_ICON_APP },
	{ "Disk",      "/volumes/disk/",     UI_ICON_DISK },
	{ "System",    "/system/",           UI_ICON_SYSTEM },
	{ "Everything", "/",                 UI_ICON_FOLDER },
	{ "Recycle Bin", RECYCLE,            UI_ICON_TRASH },
};
#define PLACES ((int)(sizeof(g_places) / sizeof(g_places[0])))

static int g_win, g_nav, g_list, g_back, g_up, g_location, g_status;
static int g_name, g_new_file, g_new_folder, g_rename, g_delete, g_import, g_export;
static char g_dir[NAME_SIZE] = HOME;
static char g_history[16][NAME_SIZE];
static int  g_history_n = 0;
static entry_t g_entries[MAX_ENTRIES];
static int g_count = 0;
static char* g_names;                /* MAX_FILES x NAME_SIZE */
static int   g_delete_dialog = -1;
static int   g_empty_dialog = -1;
static int   g_restore, g_empty;           /* Recycle Bin buttons */

static int in_bin(void) { return !strcmp(g_dir, RECYCLE); }

/* Extension check, ignoring case (disk files are often upper case) */
static int ends_with(const char* s, const char* tail) {
	size_t a = strlen(s), b = strlen(tail);
	if (a < b) return 0;
	for (size_t i = 0; i < b; i++) {
		char c = s[a - b + i];
		if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
		if (c != tail[i]) return 0;
	}
	return 1;
}

static int icon_for(const entry_t* e) {
	if (e->folder) return UI_ICON_FOLDER;
	if (ends_with(e->name, ".rbx")) return UI_ICON_APP;
	if (ends_with(e->name, ".bmp") || ends_with(e->name, ".rimg")) return UI_ICON_IMAGE;
	if (ends_with(e->name, ".txt") || ends_with(e->name, ".md")) return UI_ICON_DOCUMENT;
	return UI_ICON_FILE;
}

static void format_size(int size, char* out, int max) {
	if (size >= 1024 * 1024) rt_format(out, max, "%d.%d MB", size / (1024 * 1024), (size % (1024 * 1024)) * 10 / (1024 * 1024));
	else if (size >= 1024) rt_format(out, max, "%d KB", (size + 1023) / 1024);
	else rt_format(out, max, "%d bytes", size);
}

static void path_of(const entry_t* e, char* out, int max) {
	rt_format(out, max, "%s%s%s", g_dir, e->name, e->folder ? "/" : "");
}

static int compare(const entry_t* a, const entry_t* b) {
	if (a->folder != b->folder) return b->folder - a->folder;
	/* case-insensitive by name */
	const char* x = a->name; const char* y = b->name;
	while (*x && *y) {
		char cx = (*x >= 'A' && *x <= 'Z') ? *x + 32 : *x;
		char cy = (*y >= 'A' && *y <= 'Z') ? *y + 32 : *y;
		if (cx != cy) return cx - cy;
		x++; y++;
	}
	return (int)(unsigned char)*x - (int)(unsigned char)*y;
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
			if (!rest[0]) continue;
			rt_copy(e.name, rest, sizeof(e.name));
			e.size = rt_file_size(g_names + i * NAME_SIZE);
		}
		if (e.name[0] == '.') continue;                  /* hidden */
		int dup = 0;
		for (int k = 0; k < g_count; k++)
			if (g_entries[k].folder == e.folder && !strcmp(g_entries[k].name, e.name)) { dup = 1; break; }
		if (dup) continue;
		/* insertion sort: folders first, then by name */
		int at = g_count++;
		while (at > 0 && compare(&e, &g_entries[at - 1]) < 0) { g_entries[at] = g_entries[at - 1]; at--; }
		g_entries[at] = e;
	}
}

static void update_buttons(void) {
	int sel = ui_value(g_win, g_list);
	int has = sel >= 0 && sel < g_count;
	int bin = in_bin();
	ui_show(g_win, g_name, !bin);
	ui_show(g_win, g_new_file, !bin);
	ui_show(g_win, g_new_folder, !bin);
	ui_show(g_win, g_rename, !bin);
	ui_show(g_win, g_restore, bin);
	ui_show(g_win, g_empty, bin);
	ui_enable(g_win, g_restore, bin && has);
	ui_enable(g_win, g_empty, bin && g_count > 0);
	ui_set_text(g_win, g_delete, bin ? "Delete permanently" : "Delete");
	ui_set(g_win, g_delete, UI_PROP_WIDTH, bin ? 150 : 76);
	ui_set(g_win, g_delete, UI_PROP_X, bin ? 116 : 492);
	ui_enable(g_win, g_rename, has);
	ui_enable(g_win, g_delete, has);
	ui_enable(g_win, g_export, has && !g_entries[sel].folder);
	ui_enable(g_win, g_back, g_history_n > 0);
	ui_enable(g_win, g_up, strcmp(g_dir, "/") != 0);
}

static void show_dir(void) {
	load_dir();
	ui_list_clear(g_win, g_list);
	int files = 0, folders = 0;
	for (int i = 0; i < g_count; i++) {
		char detail[NAME_SIZE + 8];
		if (in_bin()) {
			/* where it came from */
			char info[NAME_SIZE * 2], from[NAME_SIZE];
			rt_format(info, sizeof(info), "%s%s", RECYCLE_INFO, g_entries[i].name);
			if (rt_file_read(info, from, sizeof(from)) > 0) {
				char* slash = strrchr(from, '/');
				if (slash && slash[1] == '\0' && slash > from) { *slash = '\0'; slash = strrchr(from, '/'); }
				if (slash) slash[1] = '\0';
				rt_format(detail, sizeof(detail), "from %s", from);
			} else {
				rt_copy(detail, g_entries[i].folder ? "Folder" : "File", sizeof(detail));
			}
			if (g_entries[i].folder) folders++; else files++;
		} else if (g_entries[i].folder) { rt_copy(detail, "Folder", sizeof(detail)); folders++; }
		else { format_size(g_entries[i].size, detail, sizeof(detail)); files++; }
		ui_list_add(g_win, g_list, g_entries[i].name, detail, icon_for(&g_entries[i]));
	}
	ui_set_text(g_win, g_location, in_bin() ? "Recycle Bin" : g_dir);
	char text[64];
	if (!g_count) rt_copy(text, in_bin() ? "The Recycle Bin is empty" : "This folder is empty", sizeof(text));
	else rt_format(text, sizeof(text), "%d folder%s, %d file%s", folders, folders == 1 ? "" : "s",
	               files, files == 1 ? "" : "s");
	ui_set_text(g_win, g_status, text);

	/* Title: the folder's name */
	char title[96];
	char copy[NAME_SIZE];
	rt_copy(copy, g_dir, sizeof(copy));
	size_t l = strlen(copy);
	if (l > 1) copy[l - 1] = '\0';
	const char* name = strrchr(copy, '/');
	rt_format(title, sizeof(title), "%s - File Manager",
	          in_bin() ? "Recycle Bin" : (name && name[1]) ? name + 1 : "Everything");
	ui_set_text(g_win, 0, title);

	int place = -1;
	for (int i = 0; i < PLACES; i++) if (!strcmp(g_dir, g_places[i].path)) place = i;
	ui_set_value(g_win, g_nav, place);
	update_buttons();
}

static void go(const char* dir, int remember) {
	if (remember && strcmp(dir, g_dir)) {
		if (g_history_n == 16) { memmove(g_history[0], g_history[1], sizeof(g_history[0]) * 15); g_history_n--; }
		rt_copy(g_history[g_history_n++], g_dir, NAME_SIZE);
	}
	rt_copy(g_dir, dir, sizeof(g_dir));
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

static void open_entry(int i) {
	if (i < 0 || i >= g_count) return;
	if (in_bin()) {
		ui_dialog(g_win, "Recycle Bin", "Restore it first to open it.", "OK");
		return;
	}
	char path[NAME_SIZE * 2];
	path_of(&g_entries[i], path, sizeof(path));
	const char* n = g_entries[i].name;
	if (g_entries[i].folder) { go(path, 1); return; }
	if (ends_with(n, ".rbx")) { if (rt_launch(path) < 0) ui_dialog(g_win, "Open", "This program could not be started.", "OK"); return; }
	if (ends_with(n, ".stct")) {
		char target[NAME_SIZE];
		if (rt_file_read(path, target, sizeof(target)) > 0) rt_launch(target);
		return;
	}
	if (ends_with(n, ".bmp") || ends_with(n, ".rimg")) { rt_open_with("Image Viewer", path); return; }
	if (ends_with(n, ".html") || ends_with(n, ".htm")) {
		char url[200];
		rt_format(url, sizeof(url), "file://%s", path);
		rt_open_with("Browser", url);
		return;
	}
	rt_open_with("Text Editor", path);
}

static int name_from_box(char* out, int max) {
	ui_get_text(g_win, g_name, out, max);
	if (!out[0]) {
		ui_dialog(g_win, "File Manager", "Type a name in the Name box first.", "OK");
		ui_focus(g_win, g_name);
		return 0;
	}
	if (strchr(out, '/')) {
		ui_dialog(g_win, "File Manager", "A name cannot contain the / character.", "OK");
		return 0;
	}
	return 1;
}

static void select_name(const char* name) {
	for (int i = 0; i < g_count; i++)
		if (!strcmp(g_entries[i].name, name)) { ui_set_value(g_win, g_list, i); break; }
	update_buttons();
}

static void new_file(int folder) {
	char name[NAME_SIZE], path[NAME_SIZE * 2];
	if (!name_from_box(name, sizeof(name))) return;
	if (folder) rt_format(path, sizeof(path), "%s%s/" FOLDER_MARK, g_dir, name);
	else rt_format(path, sizeof(path), "%s%s", g_dir, name);
	if (rt_file_exists(path)) { ui_dialog(g_win, "File Manager", "Something with that name is already here.", "OK"); return; }
	if (!rt_file_write(path, "", 0)) { ui_dialog(g_win, "File Manager", "It could not be created here.", "OK"); return; }
	ui_set_text(g_win, g_name, "");
	show_dir();
	select_name(name);
}

/* Renames every path under a folder, or one file */
static void rename_selected(void) {
	int i = ui_value(g_win, g_list);
	if (i < 0 || i >= g_count) return;
	char name[NAME_SIZE];
	if (!name_from_box(name, sizeof(name))) return;
	char from[NAME_SIZE * 2], to[NAME_SIZE * 2];
	rt_format(from, sizeof(from), "%s%s", g_dir, g_entries[i].name);
	rt_format(to, sizeof(to), "%s%s", g_dir, name);
	if (!g_entries[i].folder) {
		if (rt_file_exists(to)) { ui_dialog(g_win, "Rename", "Something with that name is already here.", "OK"); return; }
		rt_file_rename(from, to);
	} else {
		strcat(from, "/"); strcat(to, "/");
		size_t fl = strlen(from);
		int n = rt_file_list(from, g_names, NAME_SIZE, MAX_FILES);
		for (int k = 0; k < n; k++) {
			char dest[NAME_SIZE * 2];
			rt_format(dest, sizeof(dest), "%s%s", to, g_names + k * NAME_SIZE + fl);
			rt_file_rename(g_names + k * NAME_SIZE, dest);
		}
	}
	ui_set_text(g_win, g_name, "");
	show_dir();
	select_name(name);
}

/* Every path under a folder (prefix ends in /), or the one file */
static void move_tree(const char* from, const char* to, int folder) {
	if (!folder) { rt_file_rename(from, to); return; }
	size_t fl = strlen(from);
	int n = rt_file_list(from, g_names, NAME_SIZE, MAX_FILES);
	for (int k = 0; k < n; k++) {
		char dest[NAME_SIZE * 2];
		rt_format(dest, sizeof(dest), "%s%s", to, g_names + k * NAME_SIZE + fl);
		rt_file_rename(g_names + k * NAME_SIZE, dest);
	}
}

static void delete_tree(const char* path, int folder) {
	if (!folder) { rt_file_delete(path); return; }
	int n = rt_file_list(path, g_names, NAME_SIZE, MAX_FILES);
	for (int k = 0; k < n; k++) rt_file_delete(g_names + k * NAME_SIZE);
}

static int exists_any(const char* path) {
	char probe[NAME_SIZE], dir[NAME_SIZE * 2 + 2];
	rt_format(dir, sizeof(dir), "%s/", path);
	return rt_file_exists(path) || rt_file_list(dir, probe, sizeof(probe), 1) > 0;
}

/* A name not yet used in a folder: "name", "name (2)", ... */
static void free_name(const char* folder, const char* name, char* out, int max) {
	char path[NAME_SIZE * 2];
	rt_copy(out, name, (size_t)max);
	rt_format(path, sizeof(path), "%s%s", folder, out);
	for (int n = 2; exists_any(path) && n < 1000; n++) {
		const char* dot = strrchr(name, '.');
		if (dot && dot != name) rt_format(out, max, "%.*s (%d)%s", (int)(dot - name), name, n, dot);
		else rt_format(out, max, "%s (%d)", name, n);
		rt_format(path, sizeof(path), "%s%s", folder, out);
	}
}

static void recycle_selected(void) {
	int i = ui_value(g_win, g_list);
	if (i < 0 || i >= g_count) return;
	const entry_t* e = &g_entries[i];
	char from[NAME_SIZE * 2], name[NAME_SIZE], to[NAME_SIZE * 2], info[NAME_SIZE * 2];
	rt_format(from, sizeof(from), "%s%s%s", g_dir, e->name, e->folder ? "/" : "");
	free_name(RECYCLE, e->name, name, sizeof(name));
	rt_format(to, sizeof(to), "%s%s%s", RECYCLE, name, e->folder ? "/" : "");
	move_tree(from, to, e->folder);
	/* remember where it was */
	rt_format(info, sizeof(info), "%s%s", RECYCLE_INFO, name);
	rt_file_write(info, from, (int)strlen(from));
	show_dir();
	ui_set_text(g_win, g_status, "Moved to the Recycle Bin");
}

static void restore_selected(void) {
	int i = ui_value(g_win, g_list);
	if (i < 0 || i >= g_count) return;
	const entry_t* e = &g_entries[i];
	char info[NAME_SIZE * 2], original[NAME_SIZE * 2], from[NAME_SIZE * 2];
	rt_format(info, sizeof(info), "%s%s", RECYCLE_INFO, e->name);
	int n = rt_file_read(info, original, sizeof(original));
	if (n <= 0) rt_format(original, sizeof(original), "%sdocuments/%s%s", HOME, e->name, e->folder ? "/" : "");
	original[sizeof(original) - 1] = '\0';
	/* If something new took its place meanwhile, restore beside it */
	size_t ol = strlen(original);
	int folder = e->folder;
	if (folder && ol > 1 && original[ol - 1] == '/') original[--ol] = '\0';
	char* slash = strrchr(original, '/');
	char parent[NAME_SIZE * 2], name[NAME_SIZE], to[NAME_SIZE * 2];
	rt_copy(parent, original, sizeof(parent));
	parent[slash ? (size_t)(slash - original) + 1 : 0] = '\0';
	free_name(parent, slash ? slash + 1 : original, name, sizeof(name));
	rt_format(to, sizeof(to), "%s%s%s", parent, name, folder ? "/" : "");
	rt_format(from, sizeof(from), "%s%s%s", RECYCLE, e->name, folder ? "/" : "");
	move_tree(from, to, folder);
	rt_file_delete(info);
	show_dir();
	char text[NAME_SIZE * 2 + 16];
	rt_format(text, sizeof(text), "Restored to %s", parent);
	ui_set_text(g_win, g_status, text);
}

static void delete_selected(void) {
	int i = ui_value(g_win, g_list);
	if (i < 0 || i >= g_count) return;
	char path[NAME_SIZE * 2], info[NAME_SIZE * 2];
	rt_format(path, sizeof(path), "%s%s%s", g_dir, g_entries[i].name, g_entries[i].folder ? "/" : "");
	delete_tree(path, g_entries[i].folder);
	if (in_bin()) {
		rt_format(info, sizeof(info), "%s%s", RECYCLE_INFO, g_entries[i].name);
		rt_file_delete(info);
	}
	show_dir();
}

static void empty_bin(void) {
	int n = rt_file_list(RECYCLE, g_names, NAME_SIZE, MAX_FILES);
	for (int k = 0; k < n; k++) rt_file_delete(g_names + k * NAME_SIZE);
	show_dir();
}

/* Delete: into the Recycle Bin; in the bin itself, for good (asks first).
 * Things on a disk or in the system have no bin and are deleted for good
 * too, after asking. */
static void confirm_delete(void) {
	int i = ui_value(g_win, g_list);
	if (i < 0 || i >= g_count) return;
	int has_bin = !strncmp(g_dir, HOME, strlen(HOME)) || !strncmp(g_dir, "/apps/", 6);
	if (!in_bin() && has_bin) { recycle_selected(); return; }
	char text[200];
	rt_format(text, sizeof(text), g_entries[i].folder ? "Permanently delete the folder %s and everything in it?"
	                                                  : "Permanently delete %s? This cannot be undone.", g_entries[i].name);
	g_delete_dialog = ui_dialog(g_win, "Delete", text, "Delete|Cancel");
}

static void import_disk(void) {
	int n = ritos->storage_import();
	char text[128];
	if (n < 0) rt_copy(text, "No disk was found. Start RitOS with a FAT disk attached to use it.", sizeof(text));
	else rt_format(text, sizeof(text), "%d file%s copied from the disk into Disk.", n, n == 1 ? "" : "s");
	ui_dialog(g_win, "Disk", text, "OK");
	if (n > 0) go("/volumes/disk/", 1);
}

static void export_selected(void) {
	int i = ui_value(g_win, g_list);
	if (i < 0 || i >= g_count || g_entries[i].folder) return;
	char path[NAME_SIZE * 2];
	rt_format(path, sizeof(path), "%s%s", g_dir, g_entries[i].name);
	int ok = ritos->storage_export(path);
	ui_dialog(g_win, "Disk", ok ? "The file was saved to the disk." : "The file could not be saved to the disk.", "OK");
}

static void context_menu(void) {
	int i = ui_value(g_win, g_list);
	int has = i >= 0 && i < g_count;
	ritos_menu_item items[] = {
		{ "Open", 1, has ? 0u : UI_MENU_DISABLED },
		{ "Open with Text Editor", 2, (has && !g_entries[i].folder) ? 0u : UI_MENU_DISABLED },
		{ 0, 0, UI_MENU_SEPARATOR },
		{ "Copy to disk", 3, (has && !g_entries[i].folder) ? 0u : UI_MENU_DISABLED },
		{ in_bin() ? "Restore" : "Delete", in_bin() ? 6 : 4, has ? 0u : UI_MENU_DISABLED },
		{ "Delete permanently", 7, (has && in_bin()) ? 0u : UI_MENU_DISABLED },
		{ 0, 0, UI_MENU_SEPARATOR },
		{ "Refresh", 5, 0 },
	};
	ui_menu(g_win, items, (int)(sizeof(items) / sizeof(items[0])), -1, -1);
}

int main(void) {
	g_names = (char*)malloc(MAX_FILES * NAME_SIZE);
	g_win = ui_window("File Manager", W, H, UI_WINDOW_RESIZABLE);
	if (g_win < 0 || !g_names) return 1;

	/* Toolbar */
	g_back = ui_button(g_win, 12, 10, 36, 32, "←");
	ui_style(g_win, g_back, UI_STYLE_SUBTLE);
	g_up = ui_button(g_win, 52, 10, 36, 32, "↑");
	ui_style(g_win, g_up, UI_STYLE_SUBTLE);
	g_location = ui_textbox(g_win, 96, 10, W - 108 - 248, 32, "Folder path");
	ui_anchor(g_win, g_location, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_RIGHT);
	g_import = ui_button(g_win, W - 248, 10, 116, 32, "Import disk");
	g_export = ui_button(g_win, W - 128, 10, 116, 32, "Copy to disk");
	ui_style(g_win, g_import, UI_STYLE_SUBTLE);
	ui_style(g_win, g_export, UI_STYLE_SUBTLE);
	ui_anchor(g_win, g_import, UI_ANCHOR_RIGHT | UI_ANCHOR_TOP);
	ui_anchor(g_win, g_export, UI_ANCHOR_RIGHT | UI_ANCHOR_TOP);

	/* Places */
	g_nav = ui_list(g_win, 8, 52, NAV_W, H - 104);
	ui_style(g_win, g_nav, UI_STYLE_NAV);
	ui_anchor(g_win, g_nav, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_BOTTOM);
	for (int i = 0; i < PLACES; i++) ui_list_add(g_win, g_nav, g_places[i].name, 0, g_places[i].icon);

	/* Files */
	int card = ui_card(g_win, NAV_W + 16, 52, W - NAV_W - 28, H - 104);
	ui_anchor(g_win, card, UI_ANCHOR_ALL);
	g_list = ui_list(g_win, NAV_W + 20, 56, W - NAV_W - 36, H - 112);
	ui_anchor(g_win, g_list, UI_ANCHOR_ALL);

	/* Bottom bar: name box and actions */
	int y = H - 42;
	g_name = ui_textbox(g_win, 12, y, 200, 32, "Name");
	ui_anchor(g_win, g_name, UI_ANCHOR_LEFT | UI_ANCHOR_BOTTOM);
	g_new_file = ui_button(g_win, 220, y, 84, 32, "New file");
	g_new_folder = ui_button(g_win, 308, y, 96, 32, "New folder");
	g_rename = ui_button(g_win, 408, y, 80, 32, "Rename");
	g_delete = ui_button(g_win, 492, y, 76, 32, "Delete");
	/* in the Recycle Bin instead of the name box and the new buttons */
	g_restore = ui_button(g_win, 12, y, 96, 32, "Restore");
	ui_style(g_win, g_restore, UI_STYLE_ACCENT);
	g_empty = ui_button(g_win, 274, y, 160, 32, "Empty Recycle Bin");
	int bottom[] = { g_new_file, g_new_folder, g_rename, g_delete, g_restore, g_empty };
	for (int i = 0; i < 6; i++) ui_anchor(g_win, bottom[i], UI_ANCHOR_LEFT | UI_ANCHOR_BOTTOM);
	g_status = ui_label(g_win, 584, y + 7, W - 584 - 16, 20, "");
	ui_style(g_win, g_status, UI_TEXT_CAPTION | UI_TEXT_SECONDARY | UI_ALIGN_RIGHT);
	ui_anchor(g_win, g_status, UI_ANCHOR_LEFT | UI_ANCHOR_RIGHT | UI_ANCHOR_BOTTOM);

	char argument[NAME_SIZE];
	if (rt_argument(argument, sizeof(argument)) && argument[0] == '/') go(argument, 0);
	else show_dir();
	ui_focus(g_win, g_list);

	ritos_event e;
	while (ui_wait(&e, 0)) {
		switch (e.type) {
		case RITOS_EVENT_CLOSE:
			return 0;
		case UI_EVENT_CHANGE:
			if (e.x == g_nav && e.y >= 0 && e.y < PLACES) go(g_places[e.y].path, 1);
			else if (e.x == g_list) update_buttons();
			break;
		case UI_EVENT_SUBMIT:
			if (e.x == g_list) open_entry(e.y);
			else if (e.x == g_location) {
				char dir[NAME_SIZE];
				ui_get_text(g_win, g_location, dir, sizeof(dir));
				if (dir[0] == '/') go(dir, 1);
			} else if (e.x == g_name) new_file(0);
			break;
		case UI_EVENT_CLICK:
			if (e.x == g_back && g_history_n > 0) { g_history_n--; go(g_history[g_history_n], 0); }
			else if (e.x == g_up) go_up();
			else if (e.x == g_new_file) new_file(0);
			else if (e.x == g_new_folder) new_file(1);
			else if (e.x == g_rename) rename_selected();
			else if (e.x == g_delete) confirm_delete();
			else if (e.x == g_restore) restore_selected();
			else if (e.x == g_empty)
				g_empty_dialog = ui_dialog(g_win, "Recycle Bin",
				                           "Permanently delete everything in the Recycle Bin?", "Empty|Cancel");
			else if (e.x == g_import) import_disk();
			else if (e.x == g_export) export_selected();
			break;
		case UI_EVENT_DIALOG:
			if (e.y == g_delete_dialog && e.x == 0) delete_selected();
			if (e.y == g_empty_dialog && e.x == 0) empty_bin();
			break;
		case UI_EVENT_CONTEXT:
			if (e.x == g_list) context_menu();
			break;
		case UI_EVENT_MENU:
			if (e.x == 1) open_entry(ui_value(g_win, g_list));
			else if (e.x == 2) {
				int i = ui_value(g_win, g_list);
				char path[NAME_SIZE * 2];
				if (i >= 0 && i < g_count) { path_of(&g_entries[i], path, sizeof(path)); rt_open_with("Text Editor", path); }
			}
			else if (e.x == 3) export_selected();
			else if (e.x == 4) confirm_delete();
			else if (e.x == 5) show_dir();
			else if (e.x == 6) restore_selected();
			else if (e.x == 7) confirm_delete();
			break;
		case RITOS_EVENT_KEY:
			if (e.key == RITOS_KEY_DELETE) confirm_delete();
			else if (e.key == '\b') go_up();
			break;
		}
	}
	return 0;
}
