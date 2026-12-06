// SPDX-License-Identifier: GPL-2.0-only
/*
 * Browser - the RitOS web browser.
 *
 * Fetches pages over HTTP (TCP through the RitOS network API) and from
 * local files, reads the HTML and lays it out as text: headings,
 * paragraphs, lists, links, quotes, code, tables as rows. Styles and
 * scripts are not run; the page follows the system's light or dark theme.
 *
 * Secure (https://) sites need TLS, which RitOS does not have yet. For
 * those, and for searching, the browser offers FrogFind
 * (http://frogfind.com), a free service that searches the web and serves
 * any site as simple HTML over plain HTTP.
 */
#include <ritos.h>

#define W        1040
#define H        720
#define BAR      56
#define STATUS   30
#define URL_MAX  1024
#define PAGE_MAX (4 * 1024 * 1024)
#define HISTORY  64

#define HOME_URL "about:home"
#define SEARCH   "http://frogfind.com/?q="
#define READER   "http://frogfind.com/read.php?a="

static int g_win, g_back, g_forward, g_reload, g_home, g_address, g_canvas, g_status;
static int g_canvas_w = W, g_canvas_h = H - BAR - STATUS;

/* ── Small text helpers ───────────────────────────────────────────────── */

static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static int starts_with_i(const char* s, const char* prefix) {
	while (*prefix) { if (lower(*s++) != lower(*prefix++)) return 0; }
	return 1;
}

static int same_i(const char* a, const char* b) {
	while (*a && *b) if (lower(*a++) != lower(*b++)) return 0;
	return *a == *b;
}

static int ends_with_i(const char* s, const char* end) {
	size_t a = strlen(s), b = strlen(end);
	return a >= b && same_i(s + a - b, end);
}

static char* find_i(const char* hay, const char* needle) {
	size_t n = strlen(needle);
	for (; *hay; hay++) {
		size_t i = 0;
		while (i < n && hay[i] && lower(hay[i]) == lower(needle[i])) i++;
		if (i == n) return (char*)hay;
	}
	return 0;
}

static int is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

/* Growing byte buffer */
typedef struct { char* data; int length, size; } buffer_t;

static int buffer_add(buffer_t* b, const char* data, int n) {
	if (b->length + n + 1 > b->size) {
		int size = b->size ? b->size : 4096;
		while (size < b->length + n + 1) size *= 2;
		char* bigger = (char*)realloc(b->data, (size_t)size);
		if (!bigger) return 0;
		b->data = bigger;
		b->size = size;
	}
	memcpy(b->data + b->length, data, (size_t)n);
	b->length += n;
	b->data[b->length] = '\0';
	return 1;
}

static void buffer_free(buffer_t* b) { free(b->data); memset(b, 0, sizeof(*b)); }

/* ── Colours (follow the system theme) ────────────────────────────────── */

static uint32_t c_page, c_text, c_muted, c_link, c_rule, c_code, c_quote;

static void pick_colours(void) {
	if (rt_dark_mode()) {
		c_page = 0xFF1F2023; c_text = 0xFFE8E8EA; c_muted = 0xFFA2A6AD;
		c_link = 0xFF79B8FF; c_rule = 0xFF3A3C41; c_code = 0xFF2A2C30; c_quote = 0xFF4A6FA5;
	} else {
		c_page = 0xFFFFFFFF; c_text = 0xFF1C1C1F; c_muted = 0xFF5F6368;
		c_link = 0xFF0B57D0; c_rule = 0xFFDADCE0; c_code = 0xFFF1F3F4; c_quote = 0xFF8AB4F8;
	}
}

/* ── Page layout ──────────────────────────────────────────────────────── */

enum { ITEM_TEXT, ITEM_RULE, ITEM_BULLET, ITEM_BOX, ITEM_BAR };

typedef struct {
	int x, y, w, h;
	int text;               /* offset in the text pool, -1 none */
	int link;               /* index in the link list, -1 none */
	uint32_t color;
	uint8_t kind, font, underline;
} item_t;

static item_t* g_items;
static int     g_item_count, g_item_size;
static buffer_t g_pool;
static int*    g_links;          /* pool offsets of link URLs */
static int     g_link_count, g_link_size;
static int     g_page_height;
static char    g_title[160];

/* layout state */
static int g_left, g_right, g_base_left;
static int g_x, g_y, g_line_first, g_line_has, g_gap, g_space;
static int g_bold, g_heading, g_mono, g_pre, g_small, g_link_now = -1, g_quote;
static int g_skip, g_in_title, g_list_depth;
static int g_list_ordered[16], g_list_number[16];
static int g_cell;

static int add_text(const char* s, int n) {
	int at = g_pool.length;
	if (!buffer_add(&g_pool, s, n) || !buffer_add(&g_pool, "", 1)) return -1;
	return at;
}

static item_t* add_item(int kind) {
	if (g_item_count == g_item_size) {
		int size = g_item_size ? g_item_size * 2 : 512;
		item_t* bigger = (item_t*)realloc(g_items, (size_t)size * sizeof(item_t));
		if (!bigger) return 0;
		g_items = bigger;
		g_item_size = size;
	}
	item_t* it = &g_items[g_item_count++];
	memset(it, 0, sizeof(*it));
	it->kind = (uint8_t)kind;
	it->text = -1;
	it->link = -1;
	return it;
}

static int add_link(const char* url) {
	if (g_link_count == g_link_size) {
		int size = g_link_size ? g_link_size * 2 : 64;
		int* bigger = (int*)realloc(g_links, (size_t)size * sizeof(int));
		if (!bigger) return -1;
		g_links = bigger;
		g_link_size = size;
	}
	int text = add_text(url, (int)strlen(url));
	if (text < 0) return -1;
	g_links[g_link_count] = text;
	return g_link_count++;
}

static int current_font(void) {
	if (g_mono) return RITOS_FONT_MONO;
	if (g_heading == 1) return RITOS_FONT_H2;
	if (g_heading == 2) return RITOS_FONT_SUBTITLE;
	if (g_heading >= 3) return RITOS_FONT_BODY_BOLD;
	if (g_bold) return RITOS_FONT_BODY_BOLD;
	if (g_small) return RITOS_FONT_SMALL;
	return RITOS_FONT_BODY;
}

static uint32_t current_colour(void) {
	return g_link_now >= 0 ? c_link : c_text;
}

static void set_left(void) {
	g_left = g_base_left + g_list_depth * 28 + g_quote * 22;
	if (g_left > g_right - 120) g_left = g_right - 120;
	if (!g_line_has) g_x = g_left;
}

/* Finish the current line: items sit on a common bottom line */
static void new_line(int force) {
	if (!g_line_has && !force) return;
	int height = gfx_font_height(current_font());
	for (int i = g_line_first; i < g_item_count; i++)
		if (g_items[i].kind == ITEM_TEXT && g_items[i].h > height) height = g_items[i].h;
	for (int i = g_line_first; i < g_item_count; i++) {
		item_t* it = &g_items[i];
		if (it->kind == ITEM_TEXT) it->y = g_y + height - it->h;
		else if (it->kind == ITEM_BULLET) it->y = g_y + height / 2 - 2;
	}
	g_y += height + (g_pre ? 1 : 5);
	g_x = g_left;
	g_line_first = g_item_count;
	g_line_has = 0;
	g_space = 0;
}

static void block(int gap) {
	new_line(0);
	if (gap > g_gap) g_gap = gap;
	g_space = 0;
}

static void start_content(void) {
	if (!g_line_has) {
		if (g_gap && g_item_count) g_y += g_gap;
		g_gap = 0;
		g_x = g_left;
		g_line_first = g_item_count;
	}
}

static void emit_word(const char* word, int n) {
	if (n <= 0) return;
	char text[256];
	if (n > 255) n = 255;
	memcpy(text, word, (size_t)n);
	text[n] = '\0';
	int font = current_font();
	int w = gfx_text_width(text, font);
	int space = g_space && g_line_has ? gfx_text_width(" ", font) : 0;
	if (g_line_has && g_x + space + w > g_right && !g_pre) {
		new_line(0);
		space = 0;
	}
	start_content();
	g_x += space;
	item_t* it = add_item(ITEM_TEXT);
	if (!it) return;
	it->x = g_x;
	it->y = g_y;
	it->w = w;
	it->h = gfx_font_height(font);
	it->font = (uint8_t)font;
	it->color = current_colour();
	it->link = g_link_now;
	it->underline = g_link_now >= 0;
	it->text = add_text(text, n);
	g_x += w;
	g_line_has = 1;
	g_space = 0;
}

/* Text between tags (entities already decoded, UTF-8) */
static void emit_text(const char* s, int n) {
	if (g_skip) return;
	if (g_in_title) {
		int l = (int)strlen(g_title);
		for (int i = 0; i < n && l < (int)sizeof(g_title) - 1; i++) {
			char c = is_space(s[i]) ? ' ' : s[i];
			if (c == ' ' && (l == 0 || g_title[l - 1] == ' ')) continue;
			g_title[l++] = c;
		}
		g_title[l] = '\0';
		return;
	}
	if (g_pre) {
		int start = 0;
		for (int i = 0; i <= n; i++) {
			if (i == n || s[i] == '\n') {
				if (i > start) {
					char line[256];
					int m = 0;
					for (int k = start; k < i && m < 250; k++) {
						if (s[k] == '\t') { do line[m++] = ' '; while (m % 4 && m < 250); }
						else if (s[k] != '\r') line[m++] = s[k];
					}
					emit_word(line, m);
				}
				if (i < n) new_line(1);
				start = i + 1;
			}
		}
		return;
	}
	int i = 0;
	while (i < n) {
		if (is_space(s[i])) { g_space = 1; i++; continue; }
		int start = i;
		while (i < n && !is_space(s[i])) i++;
		emit_word(s + start, i - start);
		if (i < n) g_space = 1;
	}
}

/* ── URLs ─────────────────────────────────────────────────────────────── */

static char g_url[URL_MAX];

/* Make href absolute against base */
static void resolve_url(const char* base, const char* href, char* out, int max) {
	while (is_space(*href)) href++;
	if (starts_with_i(href, "http://") || starts_with_i(href, "https://") ||
	    starts_with_i(href, "file:") || starts_with_i(href, "about:") ||
	    starts_with_i(href, "mailto:") || starts_with_i(href, "javascript:")) {
		rt_copy(out, href, (size_t)max);
		return;
	}
	char scheme_host[URL_MAX];
	const char* after = strstr(base, "://");
	const char* path_start = after ? strchr(after + 3, '/') : 0;
	if (after && href[0] == '/' && href[1] == '/') {
		int n = (int)(after - base) + 1;
		if (n >= max) n = max - 1;
		memcpy(out, base, (size_t)n);
		out[n] = '\0';
		rt_copy(out + n, href, (size_t)(max - n));
		return;
	}
	int host_length = path_start ? (int)(path_start - base) : (int)strlen(base);
	if (starts_with_i(base, "file://")) host_length = 7;
	if (host_length >= URL_MAX) host_length = URL_MAX - 1;
	memcpy(scheme_host, base, (size_t)host_length);
	scheme_host[host_length] = '\0';

	char path[URL_MAX];
	if (href[0] == '/') {
		rt_copy(path, href, sizeof(path));
	} else {
		const char* base_path = starts_with_i(base, "file://") ? base + 7 : (path_start ? path_start : "/");
		rt_copy(path, base_path, sizeof(path));
		char* cut = strchr(path, '?');
		if (cut) *cut = '\0';
		cut = strchr(path, '#');
		if (cut) *cut = '\0';
		if (href[0] == '?' ) { strcat(path, ""); }
		else {
			char* slash = strrchr(path, '/');
			if (slash) slash[1] = '\0'; else rt_copy(path, "/", sizeof(path));
		}
		if ((int)(strlen(path) + strlen(href)) < (int)sizeof(path) - 1) strcat(path, href);
	}
	/* Fold "./" and "../" */
	char clean[URL_MAX];
	int c = 0;
	const char* p = path;
	const char* query = strchr(path, '?');
	while (*p && c < URL_MAX - 1) {
		if (query && p >= query) { clean[c++] = *p++; continue; }
		if (p[0] == '/' && p[1] == '.' && (p[2] == '/' || p[2] == '\0')) { p += 2; continue; }
		if (p[0] == '/' && p[1] == '.' && p[2] == '.' && (p[3] == '/' || p[3] == '\0')) {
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
	if (!clean[0]) rt_copy(clean, "/", sizeof(clean));
	rt_format(out, max, "%s%s%s", scheme_host, clean[0] == '/' ? "" : "/", clean);
}

static void url_encode(const char* s, char* out, int max) {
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

/* ── HTML ─────────────────────────────────────────────────────────────── */

static int append_utf8(char* out, int at, uint32_t cp) {
	if (cp < 0x80) out[at++] = (char)cp;
	else if (cp < 0x800) { out[at++] = (char)(0xC0 | (cp >> 6)); out[at++] = (char)(0x80 | (cp & 63)); }
	else if (cp < 0x10000) {
		out[at++] = (char)(0xE0 | (cp >> 12)); out[at++] = (char)(0x80 | ((cp >> 6) & 63));
		out[at++] = (char)(0x80 | (cp & 63));
	} else {
		out[at++] = (char)(0xF0 | (cp >> 18)); out[at++] = (char)(0x80 | ((cp >> 12) & 63));
		out[at++] = (char)(0x80 | ((cp >> 6) & 63)); out[at++] = (char)(0x80 | (cp & 63));
	}
	return at;
}

static const struct { const char* name; uint32_t cp; } k_entities[] = {
	{ "amp", '&' }, { "lt", '<' }, { "gt", '>' }, { "quot", '"' }, { "apos", '\'' },
	{ "nbsp", 0xA0 }, { "copy", 0xA9 }, { "reg", 0xAE }, { "trade", 0x2122 },
	{ "mdash", 0x2014 }, { "ndash", 0x2013 }, { "hellip", 0x2026 }, { "bull", 0x2022 },
	{ "middot", 0xB7 }, { "lsquo", 0x2018 }, { "rsquo", 0x2019 }, { "ldquo", 0x201C },
	{ "rdquo", 0x201D }, { "laquo", 0xAB }, { "raquo", 0xBB }, { "deg", 0xB0 },
	{ "times", 0xD7 }, { "euro", 0x20AC }, { "pound", 0xA3 }, { "larr", 0x2190 },
	{ "rarr", 0x2192 }, { "uarr", 0x2191 }, { "darr", 0x2193 }, { "para", 0xB6 },
	{ "sect", 0xA7 }, { "eacute", 0xE9 }, { "uuml", 0xFC }, { "ouml", 0xF6 }, { "auml", 0xE4 },
};

/* Decode text: entities, and bytes that are not UTF-8 read as Latin-1 */
static int decode_text(const char* s, int n, char* out) {
	int o = 0;
	for (int i = 0; i < n; ) {
		unsigned char c = (unsigned char)s[i];
		if (c == '&') {
			int j = i + 1;
			while (j < n && j - i < 12 && s[j] != ';' && s[j] != '&' && !is_space(s[j])) j++;
			if (j < n && s[j] == ';') {
				char name[16];
				int l = j - i - 1;
				if (l > 0 && l < 15) {
					memcpy(name, s + i + 1, (size_t)l);
					name[l] = '\0';
					uint32_t cp = 0;
					if (name[0] == '#') {
						if (name[1] == 'x' || name[1] == 'X') {
							for (int k = 2; name[k]; k++) {
								char h = lower(name[k]);
								cp = cp * 16 + (uint32_t)(h >= 'a' ? h - 'a' + 10 : h - '0');
							}
						} else cp = (uint32_t)rt_atoi(name + 1);
					} else {
						for (unsigned k = 0; k < sizeof(k_entities) / sizeof(k_entities[0]); k++)
							if (!strcmp(name, k_entities[k].name)) { cp = k_entities[k].cp; break; }
					}
					if (cp && cp < 0x110000) {
						if (cp == 0xA0) cp = ' ';
						o = append_utf8(out, o, cp);
						i = j + 1;
						continue;
					}
				}
			}
			out[o++] = '&';
			i++;
			continue;
		}
		if (c < 0x80) { out[o++] = (char)c; i++; continue; }
		/* A valid UTF-8 sequence? */
		int need = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC2 ? 1 : 0;
		int ok = need && i + need < n + 1;
		for (int k = 1; ok && k <= need; k++)
			if (i + k >= n || ((unsigned char)s[i + k] & 0xC0) != 0x80) ok = 0;
		if (ok) { memcpy(out + o, s + i, (size_t)need + 1); o += need + 1; i += need + 1; }
		else { o = append_utf8(out, o, c); i++; }
	}
	out[o] = '\0';
	return o;
}

static void text_run(const char* s, int n) {
	if (g_skip || n <= 0) return;
	char* decoded = (char*)malloc((size_t)n * 4 + 8);
	if (!decoded) return;
	int m = decode_text(s, n, decoded);
	emit_text(decoded, m);
	free(decoded);
}

/* Attribute value from a tag's text ("a href=x class='y'") */
static int attribute(const char* tag, int n, const char* name, char* out, int max) {
	int l = (int)strlen(name);
	for (int i = 0; i + l < n; i++) {
		if ((i == 0 || is_space(tag[i - 1])) && starts_with_i(tag + i, name)) {
			int j = i + l;
			while (j < n && is_space(tag[j])) j++;
			if (j >= n || tag[j] != '=') continue;
			j++;
			while (j < n && is_space(tag[j])) j++;
			char quote = (j < n && (tag[j] == '"' || tag[j] == '\'')) ? tag[j++] : 0;
			int start = j;
			while (j < n && (quote ? tag[j] != quote : !is_space(tag[j]) && tag[j] != '>')) j++;
			int m = j - start;
			char* raw = (char*)malloc((size_t)m * 4 + 8);
			if (!raw) return 0;
			int d = decode_text(tag + start, m, raw);
			rt_copy(out, raw, (size_t)max);
			free(raw);
			return d > 0 || m == 0;
		}
	}
	return 0;
}

static void list_marker(void) {
	start_content();
	int depth = g_list_depth > 0 ? g_list_depth - 1 : 0;
	if (g_list_depth > 0 && g_list_ordered[depth]) {
		char number[16];
		rt_format(number, sizeof(number), "%d.", ++g_list_number[depth]);
		int font = current_font();
		item_t* it = add_item(ITEM_TEXT);
		if (!it) return;
		it->w = gfx_text_width(number, font);
		it->x = g_left - it->w - 8;
		it->h = gfx_font_height(font);
		it->font = (uint8_t)font;
		it->color = c_muted;
		it->text = add_text(number, (int)strlen(number));
	} else {
		item_t* it = add_item(ITEM_BULLET);
		if (!it) return;
		it->x = g_left - 14;
		it->w = it->h = 5;
		it->color = c_muted;
	}
	g_line_has = 1;
}

static void tag(const char* t, int n) {
	int closing = 0;
	if (n > 0 && t[0] == '/') { closing = 1; t++; n--; }
	char name[16];
	int l = 0;
	while (l < n && l < 15 && !is_space(t[l]) && t[l] != '/' && t[l] != '>') { name[l] = lower(t[l]); l++; }
	name[l] = '\0';
	if (!l) return;

	/* Content that is not shown */
	static const char* k_hidden[] = { "script", "style", "head", "svg", "template", "select", "iframe", "object", "canvas", "math" };
	for (unsigned i = 0; i < sizeof(k_hidden) / sizeof(k_hidden[0]); i++) {
		if (!strcmp(name, k_hidden[i])) {
			if (!strcmp(name, "head")) return;     /* (only its title is shown) */
			g_skip += closing ? (g_skip > 0 ? -1 : 0) : 1;
			return;
		}
	}
	if (!strcmp(name, "title")) { g_in_title = !closing; return; }
	if (g_skip) return;

	if (!strcmp(name, "br")) { if (g_line_has) new_line(0); else { start_content(); new_line(1); } return; }
	if (!strcmp(name, "p")) { block(12); return; }
	if (name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && !name[2]) {
		int level = name[1] - '0';
		if (!closing) { block(level <= 2 ? 22 : 16); g_heading = level; }
		else { new_line(0); g_heading = 0; block(level <= 2 ? 10 : 6); }
		return;
	}
	if (!strcmp(name, "hr")) {
		block(10);
		start_content();
		item_t* it = add_item(ITEM_RULE);
		if (it) { it->x = g_left; it->y = g_y; it->w = g_right - g_left; it->h = 1; it->color = c_rule; }
		g_y += 1;
		block(10);
		return;
	}
	if (!strcmp(name, "b") || !strcmp(name, "strong") || !strcmp(name, "th") || !strcmp(name, "dt")) {
		if (!strcmp(name, "th") && !closing) { if (g_cell++ && g_line_has) g_x += 24; }
		g_bold += closing ? (g_bold > 0 ? -1 : 0) : 1;
		if (!strcmp(name, "dt")) block(4);
		return;
	}
	if (!strcmp(name, "small") || !strcmp(name, "sub") || !strcmp(name, "sup")) { g_small += closing ? (g_small > 0 ? -1 : 0) : 1; return; }
	if (!strcmp(name, "code") || !strcmp(name, "tt") || !strcmp(name, "kbd") || !strcmp(name, "samp")) {
		g_mono += closing ? (g_mono > 0 ? -1 : 0) : 1;
		return;
	}
	if (!strcmp(name, "pre")) {
		if (!closing) { block(10); g_pre++; g_mono++; }
		else { new_line(0); if (g_pre) g_pre--; if (g_mono) g_mono--; block(10); }
		return;
	}
	if (!strcmp(name, "a")) {
		if (closing) { g_link_now = -1; return; }
		char href[URL_MAX], absolute[URL_MAX];
		if (attribute(t, n, "href", href, sizeof(href)) && href[0] && href[0] != '#' &&
		    !starts_with_i(href, "javascript:")) {
			resolve_url(g_url, href, absolute, sizeof(absolute));
			g_link_now = add_link(absolute);
		}
		return;
	}
	if (!strcmp(name, "ul") || !strcmp(name, "ol") || !strcmp(name, "menu")) {
		if (!closing) {
			block(g_list_depth ? 2 : 8);
			if (g_list_depth < 16) {
				g_list_ordered[g_list_depth] = name[0] == 'o';
				g_list_number[g_list_depth] = 0;
			}
			g_list_depth++;
		} else {
			new_line(0);
			if (g_list_depth > 0) g_list_depth--;
			block(g_list_depth ? 2 : 8);
		}
		set_left();
		return;
	}
	if (!strcmp(name, "li")) {
		if (!closing) { block(3); set_left(); list_marker(); }
		else new_line(0);
		return;
	}
	if (!strcmp(name, "blockquote")) {
		if (!closing) { block(10); g_quote++; }
		else { new_line(0); if (g_quote) g_quote--; block(10); }
		set_left();
		return;
	}
	if (!strcmp(name, "dd")) {
		if (!closing) { block(2); g_quote++; } else { new_line(0); if (g_quote) g_quote--; }
		set_left();
		return;
	}
	if (!strcmp(name, "tr")) { block(4); g_cell = 0; return; }
	if (!strcmp(name, "td")) { if (!closing && g_cell++ && g_line_has) { g_x += 24; g_space = 0; } return; }
	if (!strcmp(name, "img")) {
		if (closing) return;
		char alt[200];
		if (attribute(t, n, "alt", alt, sizeof(alt)) && alt[0]) {
			uint32_t saved = c_text;
			c_text = c_muted;
			char shown[220];
			rt_format(shown, sizeof(shown), "[%s]", alt);
			emit_text(shown, (int)strlen(shown));
			c_text = saved;
		}
		return;
	}
	if (!strcmp(name, "input") || !strcmp(name, "button") || !strcmp(name, "textarea")) {
		if (closing) return;
		char value[120] = "";
		char type[24] = "";
		attribute(t, n, "type", type, sizeof(type));
		if (same_i(type, "hidden")) return;
		if (!attribute(t, n, "value", value, sizeof(value)) || !value[0])
			attribute(t, n, "placeholder", value, sizeof(value));
		if (!strcmp(name, "input") && !same_i(type, "submit") && !same_i(type, "button")) {
			start_content();
			item_t* box = add_item(ITEM_BOX);
			if (box) {
				box->x = g_x + (g_line_has ? 6 : 0); box->w = 200; box->h = 26;
				box->color = c_rule; box->y = g_y;
			}
			g_x += 210;
			g_line_has = 1;
			return;
		}
		if (value[0]) {
			char shown[140];
			rt_format(shown, sizeof(shown), "[ %s ]", value);
			emit_text(shown, (int)strlen(shown));
		}
		return;
	}
	static const char* k_blocks[] = {
		"div", "section", "article", "header", "footer", "nav", "main", "aside", "form",
		"figure", "figcaption", "address", "center", "details", "summary", "fieldset",
		"table", "caption", "dl", "noscript", "body", "html", "legend", "label"
	};
	for (unsigned i = 0; i < sizeof(k_blocks) / sizeof(k_blocks[0]); i++) {
		if (!strcmp(name, k_blocks[i])) {
			if (!strcmp(name, "label")) return;
			block(!strcmp(name, "table") || !strcmp(name, "figure") ? 10 : 0);
			return;
		}
	}
}

static void layout_html(const char* html, int length) {
	int i = 0;
	while (i < length) {
		if (html[i] == '<') {
			if (i + 3 < length && html[i + 1] == '!' && html[i + 2] == '-' && html[i + 3] == '-') {
				const char* end = strstr(html + i + 4, "-->");
				i = end ? (int)(end - html) + 3 : length;
				continue;
			}
			int j = i + 1;
			if (j < length && (html[j] == '!' || html[j] == '?')) {
				while (j < length && html[j] != '>') j++;
				i = j + 1;
				continue;
			}
			if (j < length && !((html[j] >= 'a' && html[j] <= 'z') || (html[j] >= 'A' && html[j] <= 'Z') || html[j] == '/')) {
				text_run(html + i, 1);
				i++;
				continue;
			}
			char quote = 0;
			while (j < length) {
				if (quote) { if (html[j] == quote) quote = 0; }
				else if (html[j] == '"' || html[j] == '\'') quote = html[j];
				else if (html[j] == '>') break;
				j++;
			}
			tag(html + i + 1, j - i - 1);
			/* Raw text elements end only at their closing tag */
			if (g_skip) {
				char name[12];
				int l = 0;
				const char* t = html + i + 1;
				while (l < 11 && t[l] && ((t[l] >= 'a' && t[l] <= 'z') || (t[l] >= 'A' && t[l] <= 'Z'))) { name[l] = lower(t[l]); l++; }
				name[l] = '\0';
				if (!strcmp(name, "script") || !strcmp(name, "style")) {
					char closing[16];
					rt_format(closing, sizeof(closing), "</%s", name);
					char* end = find_i(html + j, closing);
					if (end) { j = (int)(end - html); i = j; continue; }
				}
			}
			i = j + 1;
			continue;
		}
		int j = i;
		while (j < length && html[j] != '<') j++;
		text_run(html + i, j - i);
		i = j;
	}
}

static void reset_layout(void) {
	g_item_count = 0;
	g_link_count = 0;
	g_pool.length = 0;
	g_title[0] = '\0';
	int content = g_canvas_w - 48;
	if (content > 860) content = 860;
	g_base_left = (g_canvas_w - content) / 2;
	g_right = g_base_left + content;
	g_y = 22;
	g_bold = g_heading = g_mono = g_pre = g_small = g_quote = g_skip = g_in_title = g_list_depth = 0;
	g_link_now = -1;
	g_line_has = 0;
	g_line_first = 0;
	g_gap = 0;
	g_space = 0;
	g_cell = 0;
	set_left();
}

/* ── The page being shown ─────────────────────────────────────────────── */

static buffer_t g_source;          /* the document */
static int      g_source_is_html;
static int      g_scroll;
static int      g_hover = -1;
static char     g_page_status[200];

static void layout(void) {
	pick_colours();
	reset_layout();
	if (g_source_is_html) {
		layout_html(g_source.data ? g_source.data : "", g_source.length);
	} else {
		g_pre = 1; g_mono = 1;
		text_run(g_source.data ? g_source.data : "", g_source.length);
	}
	new_line(0);
	g_page_height = g_y + 40;
}

static int max_scroll(void) {
	int m = g_page_height - g_canvas_h;
	return m > 0 ? m : 0;
}

static void draw(void) {
	if (g_scroll > max_scroll()) g_scroll = max_scroll();
	if (g_scroll < 0) g_scroll = 0;
	ui_canvas_begin(g_win, g_canvas);
	gfx_clear(c_page);
	int top = g_scroll, bottom = g_scroll + g_canvas_h;
	for (int i = 0; i < g_item_count; i++) {
		item_t* it = &g_items[i];
		if (it->y + it->h < top - 4 || it->y > bottom) continue;
		int y = it->y - g_scroll;
		switch (it->kind) {
		case ITEM_TEXT: {
			uint32_t colour = it->color;
			if (it->link >= 0 && it->link == g_hover) colour = rt_dark_mode() ? 0xFFB3D4FF : 0xFF0842A0;
			if (it->font == RITOS_FONT_MONO && !it->link) gfx_rect(it->x - 2, y, it->w + 4, it->h, c_code);
			gfx_text(g_pool.data + it->text, it->x, y, it->font, colour);
			if (it->underline && (it->link == g_hover)) gfx_rect(it->x, y + it->h - 2, it->w, 1, colour);
			break;
		}
		case ITEM_RULE:   gfx_rect(it->x, y, it->w, 1, it->color); break;
		case ITEM_BULLET: gfx_circle(it->x + 2, y + 2, 3, it->color); break;
		case ITEM_BOX:    gfx_round_outline(it->x, y, it->w, it->h, 4, it->color); break;
		}
	}
	/* scroll bar */
	if (g_page_height > g_canvas_h) {
		int track = g_canvas_h - 8;
		int thumb = track * g_canvas_h / g_page_height;
		if (thumb < 30) thumb = 30;
		int at = 4 + (track - thumb) * g_scroll / (max_scroll() ? max_scroll() : 1);
		gfx_round_rect(g_canvas_w - 9, at, 5, thumb, 2, rt_dark_mode() ? 0x80FFFFFF : 0x60000000);
	}
	ui_canvas_end(g_win, g_canvas);
}

static void set_status(const char* text) {
	ui_set_text(g_win, g_status, text);
}

static void show_title(void) {
	char text[220];
	if (g_title[0]) rt_format(text, sizeof(text), "%s - Browser", g_title);
	else rt_copy(text, "Browser", sizeof(text));
	ui_set_text(g_win, 0, text);
}

static void show_page(void) {
	g_scroll = 0;
	g_hover = -1;
	layout();
	draw();
	show_title();
	set_status(g_page_status);
}

/* ── Built-in pages ───────────────────────────────────────────────────── */

static const char k_home[] =
	"<html><head><title>New tab</title></head><body>"
	"<h1>Welcome to the RitOS Browser</h1>"
	"<p>Type a web address in the bar above, or words to search for, and press Enter.</p>"
	"<h2>Search the web</h2>"
	"<p>Searches go through <a href=\"http://frogfind.com/\">FrogFind</a>, which finds pages on the whole web "
	"and shows them as simple pages this browser can read.</p>"
	"<h2>Places to start</h2><ul>"
	"<li><a href=\"http://frogfind.com/\">FrogFind</a> - search the web</li>"
	"<li><a href=\"http://68k.news/\">68k.news</a> - today's news headlines</li>"
	"<li><a href=\"http://info.cern.ch/hypertext/WWW/TheProject.html\">The first website</a> (CERN, 1991)</li>"
	"<li><a href=\"http://example.com/\">example.com</a></li>"
	"<li><a href=\"file:///users/ramim/documents/Welcome.html\">Getting started with RitOS</a> (a page on this computer)</li>"
	"</ul>"
	"<h2>Good to know</h2><ul>"
	"<li>Secure sites (https://) open through FrogFind's reader, because RitOS does not do encryption (TLS) yet.</li>"
	"<li>Pages are shown as text, headings, lists and links; pictures, styles and scripts are left out.</li>"
	"<li>Pages follow the system's light or dark mode.</li>"
	"<li>Keys: Ctrl+L goes to the address bar, Ctrl+R reloads, Page Up and Page Down scroll.</li>"
	"</ul></body></html>";

static void set_html(const char* html) {
	buffer_free(&g_source);
	buffer_add(&g_source, html, (int)strlen(html));
	g_source_is_html = 1;
}

static void error_page(const char* title, const char* message, const char* url) {
	buffer_t html = { 0 };
	char part[URL_MAX * 4 + 400];
	rt_format(part, sizeof(part), "<html><head><title>%s</title></head><body><h1>%s</h1><p>%s</p><p><small>",
	          title, title, message);
	buffer_add(&html, part, (int)strlen(part));
	for (const char* c = url; *c; c++) {          /* the address, as text */
		if (*c == '<') buffer_add(&html, "&lt;", 4);
		else if (*c == '&') buffer_add(&html, "&amp;", 5);
		else buffer_add(&html, c, 1);
	}
	buffer_add(&html, "</small></p>", 12);
	if (starts_with_i(url, "https://")) {
		char encoded[URL_MAX * 3];
		url_encode(url, encoded, sizeof(encoded));
		rt_format(part, sizeof(part),
		          "<h2>Try instead</h2><ul>"
		          "<li><a href=\"" READER "%s\">Open it through FrogFind's reader</a> (a simple copy of the page)</li>"
		          "<li><a href=\"http://%s\">Try the plain http:// address</a> (works if the site still offers it)</li></ul>",
		          encoded, url + 8);
		buffer_add(&html, part, (int)strlen(part));
	}
	const char* tail = "<p><a href=\"" HOME_URL "\">Go to the start page</a></p></body></html>";
	buffer_add(&html, tail, (int)strlen(tail));
	buffer_free(&g_source);
	g_source = html;
	g_source_is_html = 1;
}

/* ── HTTP ─────────────────────────────────────────────────────────────── */

static int g_stop;

/* Keep the window alive while waiting for the network */
static void pump(void) {
	ritos_event e;
	while (ui_wait(&e, 1)) {
		if (e.type == RITOS_EVENT_CLOSE) rt_exit(0);
		if (e.type == UI_EVENT_CLICK && e.x == g_reload) g_stop = 1;
		if (e.type == RITOS_EVENT_KEY && e.key == RITOS_KEY_ESCAPE) g_stop = 1;
	}
}

typedef struct {
	int status;
	char type[80];
	char location[URL_MAX];
	buffer_t body;
} response_t;

static int parse_url(const char* url, char* host, int host_max, int* port, char* path, int path_max) {
	const char* p = url + 7;              /* after http:// */
	int h = 0;
	while (*p && *p != '/' && *p != ':' && *p != '?' && *p != '#' && h < host_max - 1) host[h++] = *p++;
	host[h] = '\0';
	*port = 80;
	if (*p == ':') { p++; *port = rt_atoi(p); while (*p >= '0' && *p <= '9') p++; }
	if (*p == '/' || *p == '?') rt_copy(path, *p == '?' ? "/" : p, (size_t)path_max);
	else rt_copy(path, "/", (size_t)path_max);
	if (*p == '?') { rt_copy(path, "/", (size_t)path_max); strcat(path, p); }
	char* hash = strchr(path, '#');
	if (hash) *hash = '\0';
	return h > 0 && *port > 0 && *port < 65536;
}

static int header_value(const char* headers, const char* name, char* out, int max) {
	char key[64];
	rt_format(key, sizeof(key), "\n%s:", name);
	char* at = find_i(headers, key);
	if (!at) return 0;
	at += strlen(key);
	while (*at == ' ' || *at == '\t') at++;
	int n = 0;
	while (at[n] && at[n] != '\r' && at[n] != '\n' && n < max - 1) { out[n] = at[n]; n++; }
	out[n] = '\0';
	return 1;
}

static int dechunk(buffer_t* body) {
	buffer_t out = { 0 };
	int i = 0;
	while (i < body->length) {
		int size = 0, digits = 0;
		while (i < body->length) {
			char c = lower(body->data[i]);
			if (c >= '0' && c <= '9') size = size * 16 + (c - '0');
			else if (c >= 'a' && c <= 'f') size = size * 16 + (c - 'a' + 10);
			else break;
			i++; digits++;
		}
		while (i < body->length && body->data[i] != '\n') i++;
		i++;
		if (!digits || size == 0) break;
		if (i + size > body->length) size = body->length - i;
		if (size > 0) buffer_add(&out, body->data + i, size);
		i += size;
		while (i < body->length && (body->data[i] == '\r' || body->data[i] == '\n')) {
			if (body->data[i] == '\n') { i++; break; }
			i++;
		}
	}
	buffer_free(body);
	*body = out;
	return 1;
}

/* GET one URL; 1 when an answer came */
static int http_get(const char* url, response_t* r, char* error, int error_max) {
	char host[256], path[URL_MAX], text[400];
	int port;
	memset(r, 0, sizeof(*r));
	if (!parse_url(url, host, sizeof(host), &port, path, sizeof(path))) {
		rt_copy(error, "This address is not valid.", (size_t)error_max);
		return 0;
	}
	ritos_net_info info;
	rt_net_info(&info);
	if (!info.present) { rt_copy(error, "This computer has no network card RitOS can use.", (size_t)error_max); return 0; }
	/* Just after start-up the network may still be coming up */
	uint32_t waited = rt_uptime_ms();
	while ((!info.link || !info.configured) && rt_uptime_ms() - waited < 10000) {
		set_status(info.link ? "Getting a network address..." : "Waiting for the network...");
		pump();
		if (g_stop) break;
		rt_sleep_ms(100);
		rt_net_info(&info);
	}
	if (!info.link) { rt_copy(error, "The network cable is not connected.", (size_t)error_max); return 0; }
	if (!info.configured) { rt_copy(error, "No network address: the network did not answer (DHCP).", (size_t)error_max); return 0; }

	rt_format(text, sizeof(text), "Looking up %s...", host);
	set_status(text);
	pump();
	uint32_t ip;
	if (rt_resolve(host, &ip) != 0) {
		rt_format(error, error_max, "The server %s could not be found. Check the address and the network.", host);
		return 0;
	}
	rt_format(text, sizeof(text), "Connecting to %s...", host);
	set_status(text);
	pump();
	int c = rt_connect(ip, port, 10000);
	if (c <= 0) {
		rt_format(error, error_max, "%s did not answer.", host);
		return 0;
	}
	char request[URL_MAX + 600];
	int n = rt_format(request, sizeof(request),
	                  "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: Mozilla/5.0 (RitOS) RitOS-Browser/1.0\r\n"
	                  "Accept: text/html,text/plain;q=0.9,*/*;q=0.5\r\nAccept-Encoding: identity\r\n"
	                  "Accept-Language: en,bn;q=0.8\r\nConnection: close\r\n\r\n", path, host);
	if (rt_send(c, request, n) != n) {
		rt_close(c);
		rt_copy(error, "The connection broke while sending the request.", (size_t)error_max);
		return 0;
	}
	rt_format(text, sizeof(text), "Waiting for %s...", host);
	set_status(text);

	buffer_t all = { 0 };
	char chunk[8192];
	int header_end = -1, content_length = -1;
	uint32_t last_data = rt_uptime_ms();
	g_stop = 0;
	for (;;) {
		int got = rt_receive(c, chunk, sizeof(chunk), 50);
		if (got > 0) {
			if (!buffer_add(&all, chunk, got) || all.length > PAGE_MAX) break;
			last_data = rt_uptime_ms();
			if (header_end < 0) {
				char* end = strstr(all.data, "\r\n\r\n");
				if (end) {
					header_end = (int)(end - all.data) + 4;
					char value[32];
					all.data[header_end - 2] = '\0';
					if (header_value(all.data, "Content-Length", value, sizeof(value))) content_length = rt_atoi(value);
					all.data[header_end - 2] = '\r';
				}
			}
			if (header_end >= 0) {
				rt_format(text, sizeof(text), "Loading %s... %d KB", host, (all.length - header_end) / 1024);
				set_status(text);
				if (content_length >= 0 && all.length - header_end >= content_length) break;
			}
		} else if (got == RITOS_NET_TIMEOUT) {
			if (rt_uptime_ms() - last_data > 20000) break;
		} else break;
		pump();
		if (g_stop) break;
	}
	rt_close(c);
	if (header_end < 0) {
		buffer_free(&all);
		rt_copy(error, g_stop ? "Loading was stopped." : "The server sent no answer.", (size_t)error_max);
		return 0;
	}
	all.data[header_end - 2] = '\0';
	const char* status = strchr(all.data, ' ');
	r->status = status ? rt_atoi(status + 1) : 0;
	header_value(all.data, "Content-Type", r->type, sizeof(r->type));
	header_value(all.data, "Location", r->location, sizeof(r->location));
	char encoding[40] = "";
	header_value(all.data, "Transfer-Encoding", encoding, sizeof(encoding));
	buffer_add(&r->body, all.data + header_end, all.length - header_end);
	buffer_free(&all);
	if (find_i(encoding, "chunked")) dechunk(&r->body);
	return 1;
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
	rt_format(url, max, "http://%s", t);
}

static void load(const char* address, int remember) {
	char url[URL_MAX];
	normalize(address, url, sizeof(url));
	rt_copy(g_url, url, sizeof(g_url));
	ui_set_text(g_win, g_address, url);
	g_page_status[0] = '\0';

	if (starts_with_i(url, "about:")) {
		set_html(k_home);
		rt_copy(g_page_status, "Start page", sizeof(g_page_status));
	} else if (starts_with_i(url, "file:")) {
		const char* path = url + 5;
		while (path[0] == '/' && path[1] == '/') path++;
		int length = 0;
		char* data = rt_file_load(path, &length);
		if (!data) {
			error_page("File not found", "There is no file at this place on this computer.", url);
		} else {
			buffer_free(&g_source);
			buffer_add(&g_source, data, length);
			free(data);
			g_source_is_html = ends_with_i(path, ".html") || ends_with_i(path, ".htm");
			rt_format(g_page_status, sizeof(g_page_status), "%s - %d KB", path, (length + 1023) / 1024);
		}
	} else if (starts_with_i(url, "https://")) {
		error_page("This is a secure site",
		           "Secure sites (https) need encryption, which RitOS does not have yet. "
		           "You can still read this page:", url);
	} else if (starts_with_i(url, "http://")) {
		ui_set_text(g_win, g_reload, "Stop");
		char current[URL_MAX], error[300];
		rt_copy(current, url, sizeof(current));
		response_t r;
		int ok = 0;
		for (int hop = 0; hop < 6; hop++) {
			if (!http_get(current, &r, error, sizeof(error))) { ok = 0; break; }
			ok = 1;
			if (r.status >= 300 && r.status < 400 && r.location[0]) {
				char next[URL_MAX];
				resolve_url(current, r.location, next, sizeof(next));
				buffer_free(&r.body);
				rt_copy(current, next, sizeof(current));
				if (!starts_with_i(current, "http://")) break;
				continue;
			}
			break;
		}
		ui_set_text(g_win, g_reload, "Reload");
		rt_copy(g_url, current, sizeof(g_url));
		ui_set_text(g_win, g_address, current);
		if (!ok) {
			error_page("This page could not be opened", error, current);
		} else if (starts_with_i(current, "https://")) {
			error_page("The site moved to a secure address",
			           "It now answers only on https, which needs encryption RitOS does not have yet.", current);
		} else if (r.status >= 400) {
			char message[200];
			rt_format(message, sizeof(message), "The server answered with error %d.", r.status);
			if (r.body.length && find_i(r.type, "html")) {
				buffer_free(&g_source);
				g_source = r.body;
				g_source_is_html = 1;
				memset(&r.body, 0, sizeof(r.body));
			} else {
				error_page("This page could not be opened", message, current);
			}
		} else if (r.type[0] && !find_i(r.type, "text/") && !find_i(r.type, "xml") && !find_i(r.type, "json")) {
			char message[200];
			rt_format(message, sizeof(message), "This is a %s file, which the browser cannot show.", r.type);
			error_page("Cannot show this file", message, current);
		} else {
			buffer_free(&g_source);
			g_source = r.body;
			memset(&r.body, 0, sizeof(r.body));
			g_source_is_html = !r.type[0] || find_i(r.type, "html") != 0;
			rt_format(g_page_status, sizeof(g_page_status), "Done - %d KB", (g_source.length + 1023) / 1024);
		}
		buffer_free(&r.body);
	} else {
		error_page("This address is not supported", "The browser opens http://, https:// (through a reader) and file:// addresses.", url);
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
	show_page();
}

static int link_at(int x, int y) {
	int py = y + g_scroll;
	for (int i = 0; i < g_item_count; i++) {
		item_t* it = &g_items[i];
		if (it->link < 0 || it->kind != ITEM_TEXT) continue;
		if (x >= it->x - 2 && x < it->x + it->w + 4 && py >= it->y - 2 && py < it->y + it->h + 2) return it->link;
	}
	return -1;
}

static void scroll_by(int dy) {
	int before = g_scroll;
	g_scroll += dy;
	if (g_scroll > max_scroll()) g_scroll = max_scroll();
	if (g_scroll < 0) g_scroll = 0;
	if (g_scroll != before) draw();
}

static void place_controls(int w, int h) {
	g_canvas_w = w;
	g_canvas_h = h - BAR - STATUS;
	if (g_canvas_h < 50) g_canvas_h = 50;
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
	g_status = ui_label(g_win, 14, H - STATUS + 6, W - 28, 18, "");
	ui_style(g_win, g_status, UI_TEXT_CAPTION | UI_TEXT_SECONDARY);
	ui_anchor(g_win, g_status, UI_ANCHOR_LEFT | UI_ANCHOR_RIGHT | UI_ANCHOR_BOTTOM);

	char argument[URL_MAX];
	if (rt_argument(argument, sizeof(argument)) && argument[0]) load(argument, 1);
	else load(HOME_URL, 1);
	if (!strcmp(g_url, HOME_URL)) ui_focus(g_win, g_address);

	ritos_event e;
	while (ui_wait(&e, 0)) {
		if (e.type == RITOS_EVENT_CLOSE) break;
		if (e.type == UI_EVENT_CLICK) {
			if (e.x == g_back && g_history_at > 0) { g_history_at--; load(g_history[g_history_at], 0); }
			else if (e.x == g_forward && g_history_at < g_history_count - 1) { g_history_at++; load(g_history[g_history_at], 0); }
			else if (e.x == g_reload) load(g_url, 0);
			else if (e.x == g_home) load(HOME_URL, 1);
		} else if (e.type == UI_EVENT_SUBMIT && e.x == g_address) {
			char typed[URL_MAX];
			ui_get_text(g_win, g_address, typed, sizeof(typed));
			load(typed, 1);
		} else if (e.type == RITOS_EVENT_RESIZE) {
			place_controls(e.x, e.y);
			int link_y = g_scroll;
			layout();
			g_scroll = link_y;
			draw();
		} else if (e.type == RITOS_EVENT_SETTINGS_CHANGED) {
			layout();
			draw();
		} else if (e.type == RITOS_EVENT_MOUSE_WHEEL) {
			scroll_by((int)e.key * 60);
		} else if (e.type == UI_EVENT_POINTER_MOVE && (int)e.key == g_canvas) {
			int link = link_at(e.x, e.y);
			if (link != g_hover) {
				g_hover = link;
				draw();
				set_status(link >= 0 ? g_pool.data + g_links[link] : g_page_status);
			}
		} else if (e.type == UI_EVENT_POINTER_DOWN && (int)e.key == g_canvas) {
			if (e.x >= g_canvas_w - 14 && g_page_height > g_canvas_h) {
				int target = e.y * (g_page_height / g_canvas_h) + (e.y * (g_page_height % g_canvas_h)) / g_canvas_h - g_canvas_h / 2;
				scroll_by(target - g_scroll);
				continue;
			}
			int link = link_at(e.x, e.y);
			if (link >= 0 && (e.buttons & 1)) {
				char url[URL_MAX];
				rt_copy(url, g_pool.data + g_links[link], sizeof(url));
				if (starts_with_i(url, "mailto:")) set_status("E-mail links need a mail app, which RitOS does not have yet.");
				else load(url, 1);
			}
		} else if (e.type == RITOS_EVENT_KEY) {
			uint32_t k = e.key & ~RITOS_KEY_SHIFT;
			if (k == RITOS_KEY_PAGE_DOWN || k == ' ') scroll_by(g_canvas_h - 60);
			else if (k == RITOS_KEY_PAGE_UP) scroll_by(-(g_canvas_h - 60));
			else if (k == RITOS_KEY_DOWN) scroll_by(60);
			else if (k == RITOS_KEY_UP) scroll_by(-60);
			else if (k == RITOS_KEY_HOME) scroll_by(-g_scroll);
			else if (k == RITOS_KEY_END) scroll_by(max_scroll() - g_scroll);
			else if (e.key == RITOS_KEY_CTRL('l')) ui_focus(g_win, g_address);
			else if (e.key == RITOS_KEY_CTRL('r')) load(g_url, 0);
		}
	}
	return 0;
}
