// SPDX-License-Identifier: GPL-2.0-only
/*
 * Image Viewer - shows BMP pictures (24 and 32-bit, uncompressed) and
 * RitOS raw images (.rimg: "RIMG", uint32 width, uint32 height, then
 * width*height ARGB pixels).
 *
 * Left and Right show the other pictures in the same folder.
 */
#include <ritos.h>

#define W 820
#define H 560
#define MAX_PICTURES 128
#define NAME_SIZE 128

#ifndef RITOS_USER_NAME
#define RITOS_USER_NAME "ramim"
#endif
#define PICTURES "/users/" RITOS_USER_NAME "/pictures/"

static int g_win, g_image, g_prev, g_next, g_fit, g_info, g_name, g_empty;
static int g_cover = 0;
static char g_path[NAME_SIZE] = "";
static char* g_folder_names;
static int g_folder_count = 0, g_folder_at = -1;

static uint32_t read32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t read16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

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

static int is_picture(const char* name) { return has_ext(name, ".bmp") || has_ext(name, ".rimg"); }

/* Decodes into a new ARGB buffer; returns 0 if the format is unknown */
static uint32_t* decode(const uint8_t* data, int length, int* w, int* h, const char** error) {
	*error = "This file is not a picture RitOS can show.";
	if (length >= 12 && !memcmp(data, "RIMG", 4)) {
		*w = (int)read32(data + 4); *h = (int)read32(data + 8);
		if (*w <= 0 || *h <= 0 || *w > 4096 || *h > 4096 || 12 + *w * *h * 4 > length) return 0;
		uint32_t* px = (uint32_t*)malloc((size_t)*w * *h * 4);
		if (px) memcpy(px, data + 12, (size_t)*w * *h * 4);
		return px;
	}
	if (length < 54 || data[0] != 'B' || data[1] != 'M') return 0;
	uint32_t offset = read32(data + 10);
	int width = (int)read32(data + 18);
	int height = (int)read32(data + 22);
	int bits = read16(data + 28);
	uint32_t compression = read32(data + 30);
	int top_down = height < 0;
	if (top_down) height = -height;
	if ((bits != 24 && bits != 32) || (compression != 0 && compression != 3)) {
		*error = "Only uncompressed 24 and 32-bit BMP pictures are supported.";
		return 0;
	}
	if (width <= 0 || height <= 0 || width > 4096 || height > 4096) return 0;
	int stride = ((width * bits / 8) + 3) & ~3;
	if ((int)offset + stride * height > length) return 0;
	uint32_t* px = (uint32_t*)malloc((size_t)width * height * 4);
	if (!px) { *error = "There is not enough memory for this picture."; return 0; }
	for (int y = 0; y < height; y++) {
		const uint8_t* row = data + offset + (top_down ? y : height - 1 - y) * stride;
		uint32_t* out = px + y * width;
		for (int x = 0; x < width; x++) {
			const uint8_t* p = row + x * (bits / 8);
			uint32_t a = bits == 32 ? p[3] : 255;
			if (bits == 32 && compression == 0) a = 255;   /* BI_RGB: no alpha */
			out[x] = (a << 24) | ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0];
		}
	}
	*w = width; *h = height;
	return px;
}

static void list_folder(void) {
	char dir[NAME_SIZE];
	rt_copy(dir, g_path, sizeof(dir));
	char* slash = strrchr(dir, '/');
	if (slash) slash[1] = '\0';
	int n = rt_file_list(dir, g_folder_names, NAME_SIZE, MAX_PICTURES);
	size_t dl = strlen(dir);
	g_folder_count = 0;
	g_folder_at = -1;
	for (int i = 0; i < n; i++) {
		const char* name = g_folder_names + i * NAME_SIZE;
		if (strchr(name + dl, '/') || !is_picture(name)) continue;
		if (g_folder_count != i) memmove(g_folder_names + g_folder_count * NAME_SIZE, name, NAME_SIZE);
		if (!strcmp(g_folder_names + g_folder_count * NAME_SIZE, g_path)) g_folder_at = g_folder_count;
		g_folder_count++;
	}
	ui_enable(g_win, g_prev, g_folder_count > 1);
	ui_enable(g_win, g_next, g_folder_count > 1);
}

static void open_picture(const char* path) {
	int length = 0;
	char* data = rt_file_load(path, &length);
	if (!data) {
		ui_dialog(g_win, "Image Viewer", "The picture could not be opened.", "OK");
		return;
	}
	int w = 0, h = 0;
	const char* error;
	uint32_t* px = decode((const uint8_t*)data, length, &w, &h, &error);
	free(data);
	if (!px) { ui_dialog(g_win, "Image Viewer", error, "OK"); return; }
	ui_set_image(g_win, g_image, px, w, h);
	free(px);
	rt_copy(g_path, path, sizeof(g_path));

	const char* name = strrchr(path, '/');
	name = name ? name + 1 : path;
	char text[160];
	rt_format(text, sizeof(text), "%s - Image Viewer", name);
	ui_set_text(g_win, 0, text);
	ui_set_text(g_win, g_name, name);
	rt_format(text, sizeof(text), "%d × %d pixels  •  %d KB", w, h, (length + 1023) / 1024);
	ui_set_text(g_win, g_info, text);
	ui_show(g_win, g_empty, 0);
	list_folder();
}

static void step(int delta) {
	if (g_folder_count < 2) return;
	int at = g_folder_at < 0 ? 0 : (g_folder_at + delta + g_folder_count) % g_folder_count;
	char path[NAME_SIZE];
	rt_copy(path, g_folder_names + at * NAME_SIZE, sizeof(path));
	open_picture(path);
}

static void set_fit(int cover) {
	g_cover = cover;
	ui_style(g_win, g_image, cover ? UI_STYLE_COVER : 0);
	ui_set_text(g_win, g_fit, cover ? "Fit" : "Fill");
}

int main(void) {
	g_folder_names = (char*)malloc(MAX_PICTURES * NAME_SIZE);
	g_win = ui_window("Image Viewer", W, H, UI_WINDOW_RESIZABLE);
	if (g_win < 0 || !g_folder_names) return 1;

	int stage = ui_card(g_win, 0, 0, W, H - 56);
	ui_set(g_win, stage, UI_PROP_COLOR, (int)0xFF1B1C20u);
	ui_anchor(g_win, stage, UI_ANCHOR_ALL);
	g_image = ui_image(g_win, 12, 12, W - 24, H - 80);
	ui_anchor(g_win, g_image, UI_ANCHOR_ALL);
	g_empty = ui_label(g_win, 40, (H - 56) / 2 - 12, W - 80, 24, "Open a picture from File Manager, or press Open.");
	ui_style(g_win, g_empty, UI_ALIGN_CENTER);
	ui_set(g_win, g_empty, UI_PROP_COLOR, (int)0xFFB8BCC4u);
	ui_anchor(g_win, g_empty, UI_ANCHOR_LEFT | UI_ANCHOR_RIGHT | UI_ANCHOR_TOP);

	int y = H - 46;
	g_name = ui_label(g_win, 16, y - 2, 300, 22, "");
	ui_style(g_win, g_name, UI_TEXT_STRONG);
	ui_anchor(g_win, g_name, UI_ANCHOR_LEFT | UI_ANCHOR_BOTTOM);
	g_info = ui_label(g_win, 16, y + 18, 320, 18, "");
	ui_style(g_win, g_info, UI_TEXT_CAPTION | UI_TEXT_SECONDARY);
	ui_anchor(g_win, g_info, UI_ANCHOR_LEFT | UI_ANCHOR_BOTTOM);

	int pictures = ui_button(g_win, W - 316, y, 96, 34, "Open");
	int open_request = -1;
	g_prev = ui_button(g_win, W - 212, y, 44, 34, "←");
	g_next = ui_button(g_win, W - 164, y, 44, 34, "→");
	g_fit = ui_button(g_win, W - 112, y, 96, 34, "Fill");
	int bar[] = { pictures, g_prev, g_next, g_fit };
	for (int i = 0; i < 4; i++) ui_anchor(g_win, bar[i], UI_ANCHOR_RIGHT | UI_ANCHOR_BOTTOM);
	ui_enable(g_win, g_prev, 0);
	ui_enable(g_win, g_next, 0);

	char argument[NAME_SIZE];
	if (rt_argument(argument, sizeof(argument)) && argument[0]) open_picture(argument);

	ritos_event e;
	while (ui_wait(&e, 0)) {
		if (e.type == RITOS_EVENT_CLOSE) break;
		if (e.type == UI_EVENT_CLICK) {
			if (e.x == g_prev) step(-1);
			else if (e.x == g_next) step(1);
			else if (e.x == g_fit) set_fit(!g_cover);
			else if (e.x == pictures) {
				char folder[NAME_SIZE];
				rt_copy(folder, g_path[0] ? g_path : PICTURES, sizeof(folder));
				char* slash = strrchr(folder, '/');
				if (slash && g_path[0]) slash[1] = '\0';
				open_request = ui_open_dialog(g_win, "Open picture", folder);
			}
		}
		if (e.type == UI_EVENT_FILE && e.x == open_request) {
			char path[NAME_SIZE];
			open_request = -1;
			if (e.y && rt_file_dialog_result(e.x, path, sizeof(path)) > 0) open_picture(path);
		}
		if (e.type == RITOS_EVENT_KEY) {
			if (e.key == RITOS_KEY_LEFT) step(-1);
			else if (e.key == RITOS_KEY_RIGHT || e.key == ' ') step(1);
			else if (e.key == 'f') set_fit(!g_cover);
		}
	}
	return 0;
}
