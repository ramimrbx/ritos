// SPDX-License-Identifier: GPL-2.0-only
/*
 * Browser - the RitOS web browser: window, navigation and drawing.
 *
 * Pages come over HTTP and HTTPS (net.c) or from local files. The HTML is
 * laid out with the page's style sheets (layout.c, css.c); pictures arrive
 * after the text, one by one (images.c). Forms can be filled in and sent.
 * Scripts (JavaScript) are not run.
 */
#include "browser.h"

#define W        1080
#define H        740
#define BAR      56
#define STATUS   30
#define HISTORY  64

#define HOME_URL "about:home"
#define SEARCH   "https://html.duckduckgo.com/html/?q="

static int g_win, g_back, g_forward, g_reload, g_home, g_address, g_canvas, g_status, g_edit;
static int g_canvas_w = W, g_canvas_h = H - BAR - STATUS;

/* ── Text helpers ─────────────────────────────────────────────────────── */

char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
int  is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

int starts_with_i(const char* s, const char* prefix) {
	while (*prefix) { if (lower(*s++) != lower(*prefix++)) return 0; }
	return 1;
}

int same_i(const char* a, const char* b) {
	while (*a && *b) if (lower(*a++) != lower(*b++)) return 0;
	return *a == *b;
}

int ends_with_i(const char* s, const char* end) {
	size_t a = strlen(s), b = strlen(end);
	return a >= b && same_i(s + a - b, end);
}

char* find_i(const char* hay, const char* needle) {
	size_t n = strlen(needle);
	for (; *hay; hay++) {
		size_t i = 0;
		while (i < n && hay[i] && lower(hay[i]) == lower(needle[i])) i++;
		if (i == n) return (char*)hay;
	}
	return 0;
}

int buffer_add(buffer_t* b, const char* data, int n) {
	if (n < 0) return 0;
	if (b->length + n + 1 > b->size) {
		int size = b->size ? b->size : 4096;
		while (size < b->length + n + 1) size *= 2;
		char* bigger = (char*)realloc(b->data, (size_t)size);
		if (!bigger) return 0;
		b->data = bigger;
		b->size = size;
	}
	if (n) memcpy(b->data + b->length, data, (size_t)n);
	b->length += n;
	b->data[b->length] = '\0';
	return 1;
}

void buffer_free(buffer_t* b) { free(b->data); memset(b, 0, sizeof(*b)); }

void url_encode(const char* s, char* out, int max) {
	int o = 0;
	for (; *s && o < max - 4; s++) {
		unsigned char c = (unsigned char)*s;
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
		    c == '-' || c == '_' || c == '.' || c == '~') out[o++] = (char)c;
		else if (c == ' ') out[o++] = '+';
		else { out[o++] = '%'; out[o++] = "0123456789ABCDEF"[c >> 4]; out[o++] = "0123456789ABCDEF"[c & 15]; }
	}
	out[o] = '\0';
}

static void url_decode(const char* s, char* out, int max) {
	int o = 0;
	while (*s && o < max - 1) {
		if (*s == '%' && s[1] && s[2]) {
			int hi = lower(s[1]), lo = lower(s[2]);
			hi = hi >= 'a' ? hi - 'a' + 10 : hi - '0';
			lo = lo >= 'a' ? lo - 'a' + 10 : lo - '0';
			out[o++] = (char)(hi * 16 + lo);
			s += 3;
		} else if (*s == '+') { out[o++] = ' '; s++; }
		else out[o++] = *s++;
	}
	out[o] = '\0';
}

void resolve_url(const char* base, const char* href, char* out, int max) {
	while (is_space(*href)) href++;
	if (starts_with_i(href, "http://") || starts_with_i(href, "https://") || starts_with_i(href, "file:") ||
	    starts_with_i(href, "about:") || starts_with_i(href, "mailto:") || starts_with_i(href, "javascript:") ||
	    starts_with_i(href, "data:") || starts_with_i(href, "tel:")) {
		rt_copy(out, href, (size_t)max);
		return;
	}
	const char* after = strstr(base, "://");
	if (after && href[0] == '/' && href[1] == '/') {
		int n = (int)(after - base) + 1;
		if (n >= max) n = max - 1;
		memcpy(out, base, (size_t)n);
		out[n] = '\0';
		rt_copy(out + n, href, (size_t)(max - n));
		return;
	}
	const char* path_start = after ? strchr(after + 3, '/') : 0;
	char origin[URL_MAX];
	int host_length = path_start ? (int)(path_start - base) : (int)strlen(base);
	if (starts_with_i(base, "file://")) host_length = 7;
	if (host_length >= URL_MAX) host_length = URL_MAX - 1;
	memcpy(origin, base, (size_t)host_length);
	origin[host_length] = '\0';
	char* q = strchr(origin, '?');
	if (q) *q = '\0';

	char path[URL_MAX];
	if (href[0] == '/') {
		rt_copy(path, href, sizeof(path));
	} else {
		const char* base_path = starts_with_i(base, "file://") ? base + 7 : (path_start ? path_start : "/");
		rt_copy(path, base_path, sizeof(path));
		char* cut = strchr(path, '#');
		if (cut) *cut = '\0';
		if (href[0] == '?') {
			cut = strchr(path, '?');
			if (cut) *cut = '\0';
		} else if (href[0] == '#' || !href[0]) {
			/* the same page */
		} else {
			cut = strchr(path, '?');
			if (cut) *cut = '\0';
			char* slash = strrchr(path, '/');
			if (slash) slash[1] = '\0'; else rt_copy(path, "/", sizeof(path));
		}
		if (href[0] != '#' && strlen(path) + strlen(href) < sizeof(path) - 1) strcat(path, href);
	}
	char* hash = strchr(path, '#');
	if (hash) *hash = '\0';
	/* Fold "./" and "../" in the path part */
	char clean[URL_MAX];
	int c = 0;
	const char* p = path;
	const char* query = strchr(path, '?');
	while (*p && c < URL_MAX - 1) {
		if (query && p >= query) { clean[c++] = *p++; continue; }
		if (p[0] == '/' && p[1] == '.' && (p[2] == '/' || p[2] == '\0' || p[2] == '?')) { p += 2; continue; }
		if (p[0] == '/' && p[1] == '.' && p[2] == '.' && (p[3] == '/' || p[3] == '\0' || p[3] == '?')) {
			while (c > 0 && clean[c - 1] != '/') c--;
			if (c > 0) c--;
			while (c > 0 && clean[c - 1] != '/') c--;
			if (c > 0) c--;
			p += 3;
			continue;
		}
		clean[c++] = *p++;
	}
	clean[c] = '\0';
	if (!clean[0] || clean[0] == '?') {
		memmove(clean + 1, clean, strlen(clean) + 1);
		clean[0] = '/';
	}
	rt_format(out, max, "%s%s%s", origin, clean[0] == '/' ? "" : "/", clean);
}

/* ── Theme ────────────────────────────────────────────────────────────── */

static uint32_t c_muted, c_link, c_rule, c_code, c_field, c_field_text, c_button, c_hover;

static void pick_colours(void) {
	if (rt_dark_mode()) {
		c_muted = 0xFFA2A6AD; c_link = 0xFF79B8FF; c_rule = 0xFF4A4D55; c_code = 0xFF2A2C30;
		c_field = 0xFF2B2D31; c_field_text = 0xFFE8E8EA; c_button = 0xFF3A3D44; c_hover = 0xFFB3D4FF;
	} else {
		c_muted = 0xFF5F6368; c_link = 0xFF0B57D0; c_rule = 0xFFC4C7CC; c_code = 0xFFF1F3F4;
		c_field = 0xFFFFFFFF; c_field_text = 0xFF1C1C1F; c_button = 0xFFE8EAED; c_hover = 0xFF0842A0;
	}
}

/* ── Events that arrive while loading ─────────────────────────────────── */

static ritos_event g_queue[32];
static int g_queue_count;
static int g_stop;
static int g_loading;          /* the page itself (not pictures) is loading */
static int g_scroll;
static void scroll_by(int dy);

void set_status(const char* text) { ui_set_text(g_win, g_status, text); }

int pump(void) {
	ritos_event e;
	while (ui_wait(&e, 1)) {
		if (e.type == RITOS_EVENT_CLOSE) rt_exit(0);
		if ((e.type == UI_EVENT_CLICK && e.x == g_reload && g_loading) ||
		    (e.type == RITOS_EVENT_KEY && e.key == RITOS_KEY_ESCAPE)) { g_stop = 1; continue; }
		if (e.type == RITOS_EVENT_MOUSE_WHEEL && !g_loading) { scroll_by((int)e.key * 60); continue; }
		if (e.type == UI_EVENT_POINTER_MOVE) continue;
		if (g_queue_count < 32) g_queue[g_queue_count++] = e;
	}
	return g_stop || (!g_loading && g_queue_count > 0);
}

static int next_queued(ritos_event* e) {
	if (!g_queue_count) return 0;
	*e = g_queue[0];
	memmove(g_queue, g_queue + 1, sizeof(ritos_event) * (size_t)(--g_queue_count));
	return 1;
}

/* ── The page ─────────────────────────────────────────────────────────── */

static char     g_url[URL_MAX];
static buffer_t g_source;
static int      g_is_html;
static int      g_hover = -1;
static char     g_page_status[200];
static int      g_edit_field = -1, g_edit_item = -1;
static uint32_t g_refresh_at;

static void layout(void) {
	pick_colours();
	layout_page(g_source.data, g_source.length, g_is_html, g_canvas_w, rt_dark_mode());
}

static int max_scroll(void) {
	int m = g_page_height - g_canvas_h;
	return m > 0 ? m : 0;
}

/* Text cut to fit a width */
static void fit_text(const char* text, int font, int width, char* out, int max) {
	rt_copy(out, text, (size_t)max);
	int n = (int)strlen(out);
	while (n > 0 && gfx_text_width(out, font) > width) {
		n--;
		while (n > 0 && ((unsigned char)out[n] & 0xC0) == 0x80) n--;
		out[n] = '\0';
	}
}

static void draw(void) {
	if (g_scroll > max_scroll()) g_scroll = max_scroll();
	if (g_scroll < 0) g_scroll = 0;
	ui_canvas_begin(g_win, g_canvas);
	gfx_clear(g_page_colour);
	int top = g_scroll, bottom = g_scroll + g_canvas_h;
	for (int i = 0; i < g_item_count; i++) {
		item_t* it = &g_items[i];
		if (it->y + it->h < top - 4 || it->y > bottom) continue;
		int y = it->y - g_scroll;
		switch (it->kind) {
		case ITEM_TEXT: {
			int hovered = it->link >= 0 && it->link == g_hover;
			uint32_t colour = hovered ? c_hover : it->color;
			if (it->font == RITOS_FONT_MONO && it->link < 0) gfx_rect(it->x - 2, y, it->w + 4, it->h, c_code);
			gfx_text(item_text(it), it->x, y, it->font, colour);
			if (hovered || (it->underline && it->link < 0)) gfx_rect(it->x, y + it->h - 2, it->w, 1, colour);
			break;
		}
		case ITEM_RULE:   gfx_rect(it->x, y, it->w, 1, c_rule); break;
		case ITEM_BULLET: gfx_circle(it->x + 2, y + 2, 3, it->color); break;
		case ITEM_BOX:    gfx_round_rect(it->x, y, it->w, it->h, 6, c_code); break;
		case ITEM_IMAGE:
			if (it->image && it->image->argb)
				gfx_image_scaled(it->image->argb, it->image->w, it->image->h, it->x, y, it->w, it->h);
			if (it->link >= 0 && it->link == g_hover) gfx_round_outline(it->x - 2, y - 2, it->w + 4, it->h + 4, 4, c_hover);
			break;
		case ITEM_BUTTON:
			gfx_round_rect(it->x, y, it->w, it->h, 6, c_button);
			gfx_round_outline(it->x, y, it->w, it->h, 6, c_rule);
			gfx_text(item_text(it), it->x + 14, y + (it->h - gfx_font_height(RITOS_FONT_BODY)) / 2,
			         RITOS_FONT_BODY, c_field_text);
			break;
		case ITEM_FIELD: {
			field_t* f = it->field >= 0 && it->field < g_field_count ? &g_fields[it->field] : 0;
			if (!f) break;
			if (f->type == FIELD_CHECKBOX || f->type == FIELD_RADIO) {
				int r = f->type == FIELD_RADIO ? 9 : 4;
				gfx_round_rect(it->x, y, it->w, it->h, r, f->checked ? c_link : c_field);
				gfx_round_outline(it->x, y, it->w, it->h, r, f->checked ? c_link : c_rule);
				if (f->checked) {
					if (f->type == FIELD_RADIO) gfx_circle(it->x + 9, y + 9, 4, 0xFFFFFFFF);
					else { gfx_line(it->x + 4, y + 9, it->x + 8, y + 13, 2, 0xFFFFFFFF); gfx_line(it->x + 8, y + 13, it->x + 14, y + 5, 2, 0xFFFFFFFF); }
				}
				break;
			}
			if (i == g_edit_item) break;              /* the real text box is on top */
			gfx_round_rect(it->x, y, it->w, it->h, 6, c_field);
			gfx_round_outline(it->x, y, it->w, it->h, 6, c_rule);
			char shown[200];
			const char* text = f->type == FIELD_SELECT ? f->label : f->value;
			uint32_t colour = c_field_text;
			char stars[64];
			if (f->type == FIELD_PASSWORD && text[0]) {
				int n = (int)strlen(text);
				if (n > 40) n = 40;
				memset(stars, '*', (size_t)n);
				stars[n] = '\0';
				text = stars;
			}
			if (!text[0] && f->label[0] && f->type != FIELD_SELECT) { text = f->label; colour = c_muted; }
			int room = it->w - (f->type == FIELD_SELECT ? 34 : 18);
			fit_text(text, RITOS_FONT_BODY, room, shown, sizeof(shown));
			gfx_text(shown, it->x + 9, y + (it->h - gfx_font_height(RITOS_FONT_BODY)) / 2, RITOS_FONT_BODY, colour);
			if (f->type == FIELD_SELECT) {
				int ax = it->x + it->w - 18, ay = y + it->h / 2 - 2;
				gfx_line(ax - 4, ay - 2, ax, ay + 2, 2, c_muted);
				gfx_line(ax, ay + 2, ax + 4, ay - 2, 2, c_muted);
			}
			break;
		}
		}
	}
	if (g_page_height > g_canvas_h) {
		int track = g_canvas_h - 8;
		int thumb = track * g_canvas_h / g_page_height;
		if (thumb < 30) thumb = 30;
		int at = 4 + (track - thumb) * g_scroll / (max_scroll() ? max_scroll() : 1);
		gfx_round_rect(g_canvas_w - 9, at, 5, thumb, 2, rt_dark_mode() ? 0x80FFFFFF : 0x60000000);
	}
	ui_canvas_end(g_win, g_canvas);
}

static void hide_edit(void) {
	if (g_edit_field >= 0) {
		ui_show(g_win, g_edit, 0);
		g_edit_field = -1;
		g_edit_item = -1;
	}
}

static void scroll_by(int dy) {
	int before = g_scroll;
	g_scroll += dy;
	if (g_scroll > max_scroll()) g_scroll = max_scroll();
	if (g_scroll < 0) g_scroll = 0;
	if (g_scroll != before) { hide_edit(); draw(); }
}

static void show_title(void) {
	char text[220];
	if (g_title[0]) rt_format(text, sizeof(text), "%s - Browser", g_title);
	else rt_copy(text, "Browser", sizeof(text));
	ui_set_text(g_win, 0, text);
}

/* ── Built-in pages ───────────────────────────────────────────────────── */

static const char k_home[] =
	"<html><head><title>New tab</title></head><body>"
	"<h1>Welcome to the RitOS Browser</h1>"
	"<p>Type a web address in the bar above, or words to search for, and press Enter.</p>"
	"<form action=\"" SEARCH "\" method=\"get\"><p><input type=\"text\" name=\"q\" size=\"40\" placeholder=\"Search the web\"> "
	"<input type=\"submit\" value=\"Search\"></p></form>"
	"<h2>Places to start</h2><ul>"
	"<li><a href=\"https://en.wikipedia.org/wiki/Main_Page\">Wikipedia</a> - the free encyclopedia</li>"
	"<li><a href=\"https://lite.cnn.com/\">CNN Lite</a> - news in plain text</li>"
	"<li><a href=\"https://text.npr.org/\">NPR Text</a> - news in plain text</li>"
	"<li><a href=\"https://html.duckduckgo.com/html/\">DuckDuckGo</a> - search</li>"
	"<li><a href=\"https://github.com/ramimrbx/ritos\">RitOS on GitHub</a></li>"
	"<li><a href=\"file:///users/ramim/documents/Welcome.html\">Getting started with RitOS</a> (a page on this computer)</li>"
	"</ul>"
	"<h2>Good to know</h2><ul>"
	"<li>Secure sites (https) are checked against trusted root certificates, like other browsers.</li>"
	"<li>Pages are shown with their text, links, pictures (PNG, JPEG, GIF) and forms, and the parts of "
	"their style sheets that set colours, sizes and what is hidden.</li>"
	"<li>Scripts (JavaScript) do not run yet, so pages built entirely by scripts stay empty.</li>"
	"<li>Keys: Ctrl+L goes to the address bar, Ctrl+R reloads, Page Up and Page Down scroll, Esc stops loading.</li>"
	"</ul></body></html>";

static void set_source(const char* text, int length, int is_html) {
	buffer_free(&g_source);
	buffer_add(&g_source, text, length);
	g_is_html = is_html;
}

static void error_page(const char* title, const char* message, const char* url) {
	buffer_t html = { 0 };
	char part[URL_MAX * 3 + 400];
	rt_format(part, sizeof(part), "<html><head><title>%s</title></head><body><h1>%s</h1><p>%s</p><p><small>",
	          title, title, message);
	buffer_add(&html, part, (int)strlen(part));
	for (const char* c = url; *c; c++) {
		if (*c == '<') buffer_add(&html, "&lt;", 4);
		else if (*c == '&') buffer_add(&html, "&amp;", 5);
		else buffer_add(&html, c, 1);
	}
	buffer_add(&html, "</small></p>", 12);
	if (starts_with_i(url, "http")) {
		char encoded[URL_MAX * 3];
		url_encode(url, encoded, sizeof(encoded));
		rt_format(part, sizeof(part),
		          "<p><a href=\"%s\">Try again</a> - <a href=\"http://frogfind.com/read.php?a=%s\">open a simple copy "
		          "through FrogFind</a></p>", url, encoded);
		buffer_add(&html, part, (int)strlen(part));
	}
	const char* tail = "<p><a href=\"" HOME_URL "\">Go to the start page</a></p></body></html>";
	buffer_add(&html, tail, (int)strlen(tail));
	buffer_free(&g_source);
	g_source = html;
	g_is_html = 1;
}

/* ── Navigation ───────────────────────────────────────────────────────── */

static char g_history[HISTORY][URL_MAX];
static int  g_history_count, g_history_at = -1;

static void update_buttons(void) {
	ui_enable(g_win, g_back, g_history_at > 0);
	ui_enable(g_win, g_forward, g_history_at < g_history_count - 1);
}

static void normalize(const char* typed, char* url, int max) {
	while (is_space(*typed)) typed++;
	char t[URL_MAX];
	rt_copy(t, typed, sizeof(t));
	int l = (int)strlen(t);
	while (l && is_space(t[l - 1])) t[--l] = '\0';
	if (!t[0]) { rt_copy(url, HOME_URL, (size_t)max); return; }
	if (starts_with_i(t, "http://") || starts_with_i(t, "https://") || starts_with_i(t, "file:") ||
	    starts_with_i(t, "about:")) { rt_copy(url, t, (size_t)max); return; }
	if (t[0] == '/') { rt_format(url, max, "file://%s", t); return; }
	int has_dot = strchr(t, '.') != 0 || starts_with_i(t, "localhost");
	if (strchr(t, ' ') || !has_dot) {
		char q[URL_MAX * 3];
		url_encode(t, q, sizeof(q));
		rt_format(url, max, SEARCH "%s", q);
		return;
	}
	rt_format(url, max, "https://%s", t);
}

static void show_page(int keep_scroll) {
	hide_edit();
	if (!keep_scroll) g_scroll = 0;
	g_hover = -1;
	layout();
	draw();
	show_title();
	set_status(g_page_status);
}

static void load(const char* address, const char* post_body, int remember) {
	char url[URL_MAX];
	normalize(address, url, sizeof(url));
	/* Search result links that go through a redirect page: go straight there */
	char* jump = find_i(url, "duckduckgo.com/l/?uddg=");
	if (jump) {
		char target[URL_MAX], encoded[URL_MAX];
		rt_copy(encoded, jump + 23, sizeof(encoded));
		char* amp = strchr(encoded, '&');
		if (amp) *amp = '\0';
		url_decode(encoded, target, sizeof(target));
		if (starts_with_i(target, "http")) rt_copy(url, target, sizeof(url));
	}
	rt_copy(g_url, url, sizeof(g_url));
	ui_set_text(g_win, g_address, url);
	g_page_status[0] = '\0';
	g_refresh_at = 0;
	hide_edit();
	page_forget();
	g_stop = 0;

	if (starts_with_i(url, "about:")) {
		set_source(k_home, (int)strlen(k_home), 1);
		rt_copy(g_page_status, "Start page", sizeof(g_page_status));
	} else if (starts_with_i(url, "file:")) {
		const char* path = url + 5;
		while (path[0] == '/' && path[1] == '/') path++;
		int length = 0;
		char* data = rt_file_load(path, &length);
		if (!data) {
			error_page("File not found", "There is no file at this place on this computer.", url);
		} else {
			set_source(data, length, ends_with_i(path, ".html") || ends_with_i(path, ".htm"));
			free(data);
			rt_format(g_page_status, sizeof(g_page_status), "%s - %d KB", path, (length + 1023) / 1024);
		}
	} else if (starts_with_i(url, "http://") || starts_with_i(url, "https://")) {
		ui_set_text(g_win, g_reload, "Stop");
		g_loading = 1;
		char error[300];
		response_t r;
		int ok = http_fetch(url, post_body, &r, error, sizeof(error), 0, PAGE_MAX);
		g_loading = 0;
		ui_set_text(g_win, g_reload, "Reload");
		if (!ok) {
			error_page(g_stop ? "Loading stopped" : "This page could not be opened", error, url);
		} else {
			rt_copy(g_url, r.url, sizeof(g_url));
			ui_set_text(g_win, g_address, g_url);
			if (r.status >= 400 && !(r.body.length && find_i(r.type, "html"))) {
				char message[200];
				rt_format(message, sizeof(message), "The server answered with error %d.", r.status);
				error_page("This page could not be opened", message, g_url);
			} else if (find_i(r.type, "image/")) {
				/* A picture on its own: show it on a page */
				char html[URL_MAX + 100];
				rt_format(html, sizeof(html), "<html><body><p><img src=\"%s\"></p></body></html>", g_url);
				set_source(html, (int)strlen(html), 1);
			} else if (r.type[0] && !find_i(r.type, "text/") && !find_i(r.type, "xml") && !find_i(r.type, "json") &&
			           !find_i(r.type, "javascript")) {
				char message[200];
				rt_format(message, sizeof(message), "This is a %s file, which the browser cannot show.", r.type);
				error_page("Cannot show this file", message, g_url);
			} else {
				buffer_free(&g_source);
				g_source = r.body;
				memset(&r.body, 0, sizeof(r.body));
				g_is_html = !r.type[0] || find_i(r.type, "html") != 0;
				rt_format(g_page_status, sizeof(g_page_status), "Done - %d KB%s", (g_source.length + 1023) / 1024,
				          starts_with_i(g_url, "https://") ? ", secure connection" : "");
			}
			response_free(&r);
		}
	} else {
		error_page("This address is not supported", "The browser opens http://, https:// and file:// addresses.", url);
	}

	if (remember) {
		if (g_history_at < HISTORY - 1) g_history_at++;
		else memmove(g_history[0], g_history[1], sizeof(g_history[0]) * (HISTORY - 1));
		rt_copy(g_history[g_history_at], g_url, URL_MAX);
		g_history_count = g_history_at + 1;
	} else if (g_history_at >= 0) {
		rt_copy(g_history[g_history_at], g_url, URL_MAX);
	}
	update_buttons();
	if (g_is_html) {
		set_status("Reading the page...");
		g_loading = 1;
		page_prepare(g_source.data ? g_source.data : "", g_source.length, g_url);
		g_loading = 0;
	}
	show_page(0);
	if (g_refresh_seconds >= 0 && g_refresh_seconds <= 10 && g_refresh[0] && strcmp(g_refresh, g_url))
		g_refresh_at = rt_uptime_ms() + (uint32_t)g_refresh_seconds * 1000 + 1;
}

/* Fetch one waiting picture; lay the page out again now and then */
static uint32_t g_relayout_at;

static void load_one_image(void) {
	image_t* img = image_next_waiting();
	if (!img) return;
	char text[200], error[200];
	rt_format(text, sizeof(text), "Loading pictures... (%d left)", image_waiting_count());
	set_status(text);
	response_t r;
	img->state = 2;
	if (http_fetch(img->url, 0, &r, error, sizeof(error), 1, 4 * 1024 * 1024)) {
		if (r.status < 400 && r.body.length) {
			int room = g_canvas_w - 48;
			if (room > 900) room = 900;
			if (image_decode(img, (const unsigned char*)r.body.data, r.body.length, room)) img->state = 1;
		}
		response_free(&r);
	}
	int done = image_waiting_count() == 0;
	if (img->state == 1 && (done || rt_uptime_ms() - g_relayout_at > 700)) {
		g_relayout_at = rt_uptime_ms();
		hide_edit();
		layout();
		draw();
	} else if (done) {
		layout();
		draw();
	}
	if (done) set_status(g_page_status);
}

/* ── Forms ────────────────────────────────────────────────────────────── */

static void submit_form(int form, int button_field) {
	if (form < 0 || form >= g_form_count) return;
	buffer_t query = { 0 };
	for (int i = 0; i < g_field_count; i++) {
		field_t* f = &g_fields[i];
		if (f->form != form || !f->name[0]) continue;
		if ((f->type == FIELD_CHECKBOX || f->type == FIELD_RADIO) && !f->checked) continue;
		if (f->type == FIELD_SUBMIT && i != button_field) continue;
		char name[200], value[1600];
		url_encode(f->name, name, sizeof(name));
		url_encode(f->value, value, sizeof(value));
		if (query.length) buffer_add(&query, "&", 1);
		buffer_add(&query, name, (int)strlen(name));
		buffer_add(&query, "=", 1);
		buffer_add(&query, value, (int)strlen(value));
	}
	buffer_add(&query, "", 0);
	form_t* f = &g_forms[form];
	if (f->post) {
		char action[URL_MAX];
		rt_copy(action, f->action, sizeof(action));
		load(action, query.data, 1);
	} else {
		char url[URL_MAX];
		rt_copy(url, f->action, sizeof(url));
		char* q = strchr(url, '?');
		if (q) *q = '\0';
		int n = (int)strlen(url);
		rt_format(url + n, (int)sizeof(url) - n, "?%s", query.data);
		load(url, 0, 1);
	}
	buffer_free(&query);
}

static void commit_edit(void) {
	if (g_edit_field < 0 || g_edit_field >= g_field_count) return;
	field_t* f = &g_fields[g_edit_field];
	ui_get_text(g_win, g_edit, f->value, sizeof(f->value));
	f->changed = 1;
}

static void click_item(int index) {
	item_t* it = &g_items[index];
	if (it->field < 0 || it->field >= g_field_count) return;
	field_t* f = &g_fields[it->field];
	if (f->type == FIELD_CHECKBOX) { f->checked = !f->checked; f->changed = 1; draw(); return; }
	if (f->type == FIELD_RADIO) {
		for (int i = 0; i < g_field_count; i++)
			if (g_fields[i].type == FIELD_RADIO && g_fields[i].form == f->form && !strcmp(g_fields[i].name, f->name)) {
				g_fields[i].checked = 0;
				g_fields[i].changed = 1;
			}
		f->checked = 1;
		draw();
		return;
	}
	if (f->type == FIELD_SUBMIT) { commit_edit(); submit_form(f->form, it->field); return; }
	if (f->type == FIELD_TEXT || f->type == FIELD_PASSWORD || f->type == FIELD_TEXTAREA) {
		commit_edit();
		g_edit_field = it->field;
		g_edit_item = index;
		ui_move(g_win, g_edit, it->x, BAR + it->y - g_scroll, it->w, f->type == FIELD_TEXTAREA ? 32 : it->h);
		ui_set_text(g_win, g_edit, f->value);
		ui_show(g_win, g_edit, 1);
		ui_focus(g_win, g_edit);
		draw();
	}
}

/* ── Events ───────────────────────────────────────────────────────────── */

static int item_at(int x, int y) {
	int py = y + g_scroll;
	for (int i = g_item_count - 1; i >= 0; i--) {
		item_t* it = &g_items[i];
		if (it->link < 0 && it->field < 0) continue;
		if (x >= it->x - 2 && x < it->x + it->w + 4 && py >= it->y - 2 && py < it->y + it->h + 2) return i;
	}
	return -1;
}

static void open_link(const char* target) {
	char url[URL_MAX];
	rt_copy(url, target, sizeof(url));
	if (starts_with_i(url, "mailto:") || starts_with_i(url, "tel:"))
		set_status("This link needs an app RitOS does not have yet.");
	else load(url, 0, 1);
}

static void handle(const ritos_event* e) {
	if (e->type == UI_EVENT_CLICK) {
		if (e->x == g_back && g_history_at > 0) { g_history_at--; load(g_history[g_history_at], 0, 0); }
		else if (e->x == g_forward && g_history_at < g_history_count - 1) { g_history_at++; load(g_history[g_history_at], 0, 0); }
		else if (e->x == g_reload) load(g_url, 0, 0);
		else if (e->x == g_home) load(HOME_URL, 0, 1);
	} else if (e->type == UI_EVENT_SUBMIT && e->x == g_address) {
		char typed[URL_MAX];
		ui_get_text(g_win, g_address, typed, sizeof(typed));
		load(typed, 0, 1);
	} else if (e->type == UI_EVENT_SUBMIT && e->x == g_edit) {
		commit_edit();
		int form = g_edit_field >= 0 ? g_fields[g_edit_field].form : -1;
		hide_edit();
		if (form >= 0) {
			int button = -1;
			for (int i = 0; i < g_field_count; i++)
				if (g_fields[i].form == form && g_fields[i].type == FIELD_SUBMIT) { button = i; break; }
			submit_form(form, button);
		}
	} else if (e->type == UI_EVENT_CHANGE && e->x == g_edit) {
		commit_edit();
	} else if (e->type == RITOS_EVENT_RESIZE) {
		g_canvas_w = e->x;
		g_canvas_h = e->y - BAR - STATUS;
		if (g_canvas_h < 50) g_canvas_h = 50;
		commit_edit();
		show_page(1);
	} else if (e->type == RITOS_EVENT_SETTINGS_CHANGED) {
		commit_edit();
		show_page(1);
	} else if (e->type == RITOS_EVENT_MOUSE_WHEEL) {
		scroll_by((int)e->key * 60);
	} else if (e->type == UI_EVENT_POINTER_MOVE && (int)e->key == g_canvas) {
		int i = item_at(e->x, e->y);
		int link = i >= 0 ? g_items[i].link : -1;
		if (link != g_hover) {
			g_hover = link;
			draw();
			set_status(link >= 0 ? link_url(link) : g_page_status);
		}
	} else if (e->type == UI_EVENT_POINTER_DOWN && (int)e->key == g_canvas) {
		if (e->x >= g_canvas_w - 14 && g_page_height > g_canvas_h) {
			int target = e->y * (g_page_height / g_canvas_h) + e->y * (g_page_height % g_canvas_h) / g_canvas_h - g_canvas_h / 2;
			scroll_by(target - g_scroll);
			return;
		}
		if (!(e->buttons & 1)) return;
		int i = item_at(e->x, e->y);
		if (i < 0) { commit_edit(); hide_edit(); draw(); return; }
		if (g_items[i].field >= 0) click_item(i);
		else if (g_items[i].link >= 0) {
			char url[URL_MAX];
			rt_copy(url, link_url(g_items[i].link), sizeof(url));
			open_link(url);
		}
	} else if (e->type == RITOS_EVENT_KEY) {
		uint32_t k = e->key & ~RITOS_KEY_SHIFT;
		if (k == RITOS_KEY_PAGE_DOWN || k == ' ') scroll_by(g_canvas_h - 60);
		else if (k == RITOS_KEY_PAGE_UP) scroll_by(-(g_canvas_h - 60));
		else if (k == RITOS_KEY_DOWN) scroll_by(60);
		else if (k == RITOS_KEY_UP) scroll_by(-60);
		else if (k == RITOS_KEY_HOME) scroll_by(-g_scroll);
		else if (k == RITOS_KEY_END) scroll_by(max_scroll() - g_scroll);
		else if (e->key == RITOS_KEY_CTRL('l')) ui_focus(g_win, g_address);
		else if (e->key == RITOS_KEY_CTRL('r')) load(g_url, 0, 0);
	}
}

int main(void) {
	g_win = ui_window("Browser", W, H, UI_WINDOW_RESIZABLE);
	if (g_win < 0) return 1;
	pick_colours();

	g_back = ui_button(g_win, 10, 10, 38, 36, "←");
	g_forward = ui_button(g_win, 52, 10, 38, 36, "→");
	g_reload = ui_button(g_win, 94, 10, 76, 36, "Reload");
	g_home = ui_button(g_win, 174, 10, 64, 36, "Home");
	int bar[] = { g_back, g_forward, g_reload, g_home };
	for (int i = 0; i < 4; i++) ui_style(g_win, bar[i], UI_STYLE_SUBTLE);
	g_address = ui_textbox(g_win, 246, 11, W - 256, 34, "Search or type a web address");
	ui_anchor(g_win, g_address, UI_ANCHOR_LEFT | UI_ANCHOR_RIGHT | UI_ANCHOR_TOP);

	g_canvas = ui_canvas(g_win, 0, BAR, W, H - BAR - STATUS);
	ui_anchor(g_win, g_canvas, UI_ANCHOR_ALL);
	g_edit = ui_textbox(g_win, 0, BAR, 200, 32, "");
	ui_show(g_win, g_edit, 0);
	g_status = ui_label(g_win, 14, H - STATUS + 6, W - 28, 18, "");
	ui_style(g_win, g_status, UI_TEXT_CAPTION | UI_TEXT_SECONDARY);
	ui_anchor(g_win, g_status, UI_ANCHOR_LEFT | UI_ANCHOR_RIGHT | UI_ANCHOR_BOTTOM);

	char argument[URL_MAX];
	if (rt_argument(argument, sizeof(argument)) && argument[0]) load(argument, 0, 1);
	else load(HOME_URL, 0, 1);
	if (!strcmp(g_url, HOME_URL)) ui_focus(g_win, g_address);

	ritos_event e;
	for (;;) {
		if (next_queued(&e)) { handle(&e); continue; }
		if (g_refresh_at && (int32_t)(rt_uptime_ms() - g_refresh_at) >= 0) {
			g_refresh_at = 0;
			char target[URL_MAX];
			rt_copy(target, g_refresh, sizeof(target));
			load(target, 0, 0);
			continue;
		}
		if (image_waiting_count() > 0) {
			while (ui_wait(&e, 1)) {
				if (e.type == RITOS_EVENT_CLOSE) return 0;
				if (g_queue_count < 32) g_queue[g_queue_count++] = e;
			}
			if (g_queue_count) continue;
			g_stop = 0;
			load_one_image();
			continue;
		}
		if (!ui_wait(&e, g_refresh_at ? 200 : 0)) continue;
		if (e.type == RITOS_EVENT_CLOSE) break;
		handle(&e);
	}
	return 0;
}
