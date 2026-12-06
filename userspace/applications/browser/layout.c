// SPDX-License-Identifier: GPL-2.0-only
/*
 * HTML layout for the Browser.
 *
 * The page is read once, element by element. An element stack carries the
 * style of each open element (from the element's kind, the style sheets
 * and its style attribute) so it is restored when the element ends. Text
 * is broken into words and placed in lines across the content column;
 * pictures, form fields and buttons are placed like big words.
 */
#include "browser.h"

/* ── Results ──────────────────────────────────────────────────────────── */

item_t*  g_items;
int      g_item_count;
int      g_page_height;
char     g_title[160];
char     g_base[URL_MAX];
char     g_refresh[URL_MAX];
int      g_refresh_seconds = -1;
field_t* g_fields;
int      g_field_count;
form_t*  g_forms;
int      g_form_count;
uint32_t g_page_colour;

static int      g_item_size, g_field_size, g_form_size;
static buffer_t g_pool;
static int*     g_links;
static int      g_link_count, g_link_size;

const char* item_text(const item_t* it) { return it->text >= 0 ? g_pool.data + it->text : ""; }
const char* link_url(int link) { return (link >= 0 && link < g_link_count) ? g_pool.data + g_links[link] : ""; }

/* ── Colours ──────────────────────────────────────────────────────────── */

static uint32_t c_text, c_muted, c_link, c_rule, c_code, c_field, c_field_text, c_button;
static int g_dark;

static void colours(int dark) {
	g_dark = dark;
	if (dark) {
		g_page_colour = 0xFF1F2023; c_text = 0xFFE8E8EA; c_muted = 0xFFA2A6AD; c_link = 0xFF79B8FF;
		c_rule = 0xFF3A3C41; c_code = 0xFF2A2C30; c_field = 0xFF2B2D31; c_field_text = 0xFFE8E8EA; c_button = 0xFF3A3D44;
	} else {
		g_page_colour = 0xFFFFFFFF; c_text = 0xFF1C1C1F; c_muted = 0xFF5F6368; c_link = 0xFF0B57D0;
		c_rule = 0xFFDADCE0; c_code = 0xFFF1F3F4; c_field = 0xFFFFFFFF; c_field_text = 0xFF1C1C1F; c_button = 0xFFE8EAED;
	}
}

/* Roughly how bright a colour looks (0..1000) */
static int brightness(uint32_t c) {
	int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
	return (r * r * 213 / 255 + g * g * 715 / 255 + b * b * 72 / 255) / 255;
}

/* A site's colour, unless it would be hard to read on this page */
static uint32_t readable(uint32_t c, uint32_t fallback) {
	int a = brightness(c), p = brightness(g_page_colour);
	int hi = a > p ? a : p, lo = a > p ? p : a;
	if ((hi + 50) * 10 < (lo + 50) * 30) return fallback;     /* contrast below 3:1 */
	return c;
}

/* ── Storage ──────────────────────────────────────────────────────────── */

static int add_text(const char* s, int n) {
	int at = g_pool.length;
	if (!buffer_add(&g_pool, s, n) || !buffer_add(&g_pool, "", 1)) return -1;
	return at;
}

static item_t* add_item(int kind) {
	if (g_item_count == g_item_size) {
		int size = g_item_size ? g_item_size * 2 : 1024;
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
	it->field = -1;
	return it;
}

static int add_link(const char* url) {
	if (g_link_count == g_link_size) {
		int size = g_link_size ? g_link_size * 2 : 128;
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

/* ── Style and the element stack ──────────────────────────────────────── */

typedef struct {
	uint32_t color;
	int color_set;
	int bold, size, mono, pre, hidden, align, underline, list_none;
	int link;
	int indent;
	int form;
	int in_select, in_button;
} style_t;

#define DEPTH 256

typedef struct {
	char tag[16];
	char id[48];
	char classes[160];
	css_element_t css;
	style_t saved;
	int block;
	int flex_row;            /* lays its small children out in a row */
	int list_ordered, list_number;
	int gap_after;
} open_t;

static open_t  g_stack[DEPTH];
static int     g_depth;
static style_t g_style;

/* layout state */
static int g_width, g_left_base, g_right;
static int g_x, g_y, g_line_first, g_line_has, g_gap, g_space, g_line_align;
static int g_cell;
static int g_field_index;
static buffer_t g_capture;     /* text of a <button>, <option>, <textarea> */
static int g_capturing;

static int font_of(const style_t* s) {
	if (s->mono) return RITOS_FONT_MONO;
	switch (s->size) {
	case 4: return RITOS_FONT_H1;
	case 3: return RITOS_FONT_H2;
	case 2: return RITOS_FONT_SUBTITLE;
	case 0: return s->bold ? RITOS_FONT_BODY_BOLD : RITOS_FONT_SMALL;
	}
	return s->bold ? RITOS_FONT_BODY_BOLD : RITOS_FONT_BODY;
}

static uint32_t colour_of(const style_t* s) {
	if (s->link >= 0) return s->color_set ? readable(s->color, c_link) : c_link;
	return s->color_set ? readable(s->color, c_text) : c_text;
}

static int left(void) {
	int l = g_left_base + g_style.indent;
	if (l > g_right - 160) l = g_right - 160;
	return l;
}

/* ── Lines ────────────────────────────────────────────────────────────── */

static void new_line(int force) {
	if (!g_line_has && !force) return;
	int height = gfx_font_height(font_of(&g_style));
	if (g_line_has) height = 0;
	for (int i = g_line_first; i < g_item_count; i++) if (g_items[i].h > height) height = g_items[i].h;
	if (!height) height = 18;
	/* Alignment: move the whole line */
	int shift = 0;
	if (g_line_align && g_line_has) {
		int right_edge = 0;
		for (int i = g_line_first; i < g_item_count; i++)
			if (g_items[i].x + g_items[i].w > right_edge) right_edge = g_items[i].x + g_items[i].w;
		int room = g_right - right_edge;
		if (room > 0) shift = g_line_align == 1 ? room / 2 : room;
	}
	for (int i = g_line_first; i < g_item_count; i++) {
		item_t* it = &g_items[i];
		it->x += shift;
		if (it->kind == ITEM_BULLET) it->y = g_y + height - gfx_font_height(RITOS_FONT_BODY) / 2 - 3;
		else it->y = g_y + height - it->h;
	}
	g_y += height + (g_style.pre ? 1 : 5);
	g_x = left();
	g_line_first = g_item_count;
	g_line_has = 0;
	g_space = 0;
}

static void block_gap(int gap) {
	new_line(0);
	if (gap > g_gap) g_gap = gap;
	g_space = 0;
}

static void start_content(void) {
	if (!g_line_has) {
		if (g_gap && g_item_count) g_y += g_gap;
		g_gap = 0;
		g_x = left();
		g_line_first = g_item_count;
		g_line_align = g_style.align;
	}
}

/* Make room for a box w wide on this line (wrapping first if needed) */
static void place(int w) {
	int space = g_space && g_line_has ? 5 : 0;
	if (g_line_has && g_x + space + w > g_right && !g_style.pre) { new_line(0); space = 0; }
	start_content();
	g_x += space;
}

static void emit_word(const char* word, int n) {
	if (n <= 0) return;
	char text[256];
	if (n > 255) n = 255;
	memcpy(text, word, (size_t)n);
	text[n] = '\0';
	int font = font_of(&g_style);
	int w = gfx_text_width(text, font);
	int space = g_space && g_line_has ? gfx_text_width(" ", font) : 0;
	if (g_line_has && g_x + space + w > g_right && !g_style.pre) { new_line(0); space = 0; }
	start_content();
	g_x += space;
	item_t* it = add_item(ITEM_TEXT);
	if (!it) return;
	it->x = g_x; it->y = g_y; it->w = w;
	it->h = gfx_font_height(font);
	it->font = (uint8_t)font;
	it->color = colour_of(&g_style);
	it->link = g_style.link;
	it->underline = (uint8_t)(g_style.underline || g_style.link >= 0);
	it->text = add_text(text, n);
	g_x += w;
	g_line_has = 1;
	g_space = 0;
}

static void emit_text(const char* s, int n) {
	if (g_capturing) { buffer_add(&g_capture, s, n); return; }
	if (g_style.hidden || g_style.in_select) return;
	if (g_style.pre) {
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
				if (i < n) { if (!g_line_has) start_content(); new_line(1); }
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

/* ── Text decoding ────────────────────────────────────────────────────── */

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
	{ "shy", 0xAD }, { "zwnj", 0x200C }, { "zwj", 0x200D }, { "thinsp", 0x2009 }, { "ensp", 0x2002 },
	{ "emsp", 0x2003 }, { "check", 0x2713 }, { "hearts", 0x2665 }, { "star", 0x2606 },
};

/* Entities, and bytes that are not UTF-8 read as Latin-1 */
static int decode_text(const char* s, int n, char* out) {
	int o = 0;
	for (int i = 0; i < n; ) {
		unsigned char c = (unsigned char)s[i];
		if (c == '&') {
			int j = i + 1;
			while (j < n && j - i < 12 && s[j] != ';' && s[j] != '&' && !is_space(s[j])) j++;
			if (j < n && s[j] == ';' && j - i - 1 > 0 && j - i - 1 < 15) {
				char name[16];
				int l = j - i - 1;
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
					if (cp != 0xAD && cp != 0x200C && cp != 0x200D) o = append_utf8(out, o, cp);
					i = j + 1;
					continue;
				}
			}
			out[o++] = '&';
			i++;
			continue;
		}
		if (c < 0x80) { out[o++] = (char)c; i++; continue; }
		int need = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC2 ? 1 : 0;
		int ok = need != 0;
		for (int k = 1; ok && k <= need; k++)
			if (i + k >= n || ((unsigned char)s[i + k] & 0xC0) != 0x80) ok = 0;
		if (ok) { memcpy(out + o, s + i, (size_t)need + 1); o += need + 1; i += need + 1; }
		else { o = append_utf8(out, o, c); i++; }
	}
	out[o] = '\0';
	return o;
}

static void text_run(const char* s, int n) {
	if (n <= 0) return;
	if ((g_style.hidden || g_style.in_select) && !g_capturing) return;
	char* decoded = (char*)malloc((size_t)n * 4 + 8);
	if (!decoded) return;
	int m = decode_text(s, n, decoded);
	emit_text(decoded, m);
	free(decoded);
}

/* Attribute value from a tag's text */
static int attribute(const char* tag, int n, const char* name, char* out, int max) {
	int l = (int)strlen(name);
	char quote = 0;
	for (int i = 0; i + l <= n; i++) {
		char c = tag[i];
		if (quote) { if (c == quote) quote = 0; continue; }
		if (c == '"' || c == '\'') { quote = c; continue; }
		if ((i == 0 || is_space(tag[i - 1])) && starts_with_i(tag + i, name) &&
		    (i + l == n || tag[i + l] == '=' || is_space(tag[i + l]) || tag[i + l] == '/')) {
			int j = i + l;
			while (j < n && is_space(tag[j])) j++;
			if (j >= n || tag[j] != '=') { if (max > 0) out[0] = '\0'; return 1; }   /* bare attribute */
			j++;
			while (j < n && is_space(tag[j])) j++;
			char q = (j < n && (tag[j] == '"' || tag[j] == '\'')) ? tag[j++] : 0;
			int start = j;
			while (j < n && (q ? tag[j] != q : !is_space(tag[j]) && tag[j] != '>')) j++;
			int m = j - start;
			if (m > 8000) m = 8000;
			char* raw = (char*)malloc((size_t)m * 4 + 8);
			if (!raw) return 0;
			decode_text(tag + start, m, raw);
			rt_copy(out, raw, (size_t)max);
			free(raw);
			return 1;
		}
	}
	return 0;
}

/* ── Page preparation (title, base, refresh, style sheets) ────────────── */

static char* find_close_tag(const char* from, const char* end, const char* name) {
	char closing[20];
	rt_format(closing, sizeof(closing), "</%s", name);
	size_t l = strlen(closing);
	for (const char* p = from; p + l <= end; p++)
		if (*p == '<' && starts_with_i(p, closing)) return (char*)p;
	return 0;
}

void page_forget(void) {
	g_field_count = 0;
	g_form_count = 0;
	g_title[0] = '\0';
	g_base[0] = '\0';
	g_refresh[0] = '\0';
	g_refresh_seconds = -1;
	css_reset();
	image_forget_all();
}

void page_prepare(const char* html, int length, const char* url) {
	const char* end = html + length;
	int sheets = 0;
	rt_copy(g_base, url, sizeof(g_base));
	for (const char* p = html; p < end; p++) {
		if (*p != '<') continue;
		if (starts_with_i(p, "<!--")) {
			const char* close = strstr(p + 4, "-->");
			if (!close) break;
			p = close + 2;
			continue;
		}
		const char* tag_end = p;
		while (tag_end < end && *tag_end != '>') tag_end++;
		int n = (int)(tag_end - p - 1);
		const char* t = p + 1;
		if (starts_with_i(p, "<title") && !g_title[0]) {
			const char* close = find_close_tag(tag_end, end, "title");
			if (close) {
				int m = (int)(close - tag_end - 1);
				char* raw = (char*)malloc((size_t)m * 4 + 8);
				if (raw) {
					decode_text(tag_end + 1, m, raw);
					int o = 0;
					for (int i = 0; raw[i] && o < (int)sizeof(g_title) - 1; i++) {
						char c = is_space(raw[i]) ? ' ' : raw[i];
						if (c == ' ' && (o == 0 || g_title[o - 1] == ' ')) continue;
						g_title[o++] = c;
					}
					while (o && g_title[o - 1] == ' ') o--;
					g_title[o] = '\0';
					free(raw);
				}
			}
		} else if (starts_with_i(p, "<base") && is_space(p[5])) {
			char href[URL_MAX];
			if (attribute(t, n, "href", href, sizeof(href)) && href[0]) resolve_url(url, href, g_base, sizeof(g_base));
		} else if (starts_with_i(p, "<meta") && is_space(p[5])) {
			char equiv[32], content[URL_MAX];
			if (attribute(t, n, "http-equiv", equiv, sizeof(equiv)) && same_i(equiv, "refresh") &&
			    attribute(t, n, "content", content, sizeof(content))) {
				g_refresh_seconds = rt_atoi(content);
				char* u = find_i(content, "url=");
				if (u) {
					u += 4;
					if (*u == '\'' || *u == '"') u++;
					char* q = u + strlen(u);
					while (q > u && (q[-1] == '\'' || q[-1] == '"' || is_space(q[-1]))) *--q = '\0';
					resolve_url(g_base, u, g_refresh, sizeof(g_refresh));
				}
			}
		} else if (starts_with_i(p, "<style")) {
			const char* close = find_close_tag(tag_end, end, "style");
			char media[64];
			if (close && !(attribute(t, n, "media", media, sizeof(media)) && find_i(media, "print")))
				css_add_sheet(tag_end + 1, (int)(close - tag_end - 1));
		} else if (starts_with_i(p, "<link") && is_space(p[5]) && sheets < 8) {
			char rel[64], href[URL_MAX], media[64];
			if (attribute(t, n, "rel", rel, sizeof(rel)) && find_i(rel, "stylesheet") && !find_i(rel, "alternate") &&
			    attribute(t, n, "href", href, sizeof(href)) && href[0] &&
			    !(attribute(t, n, "media", media, sizeof(media)) && find_i(media, "print"))) {
				char absolute[URL_MAX], error[200], status[300];
				resolve_url(g_base, href, absolute, sizeof(absolute));
				if (starts_with_i(absolute, "http")) {
					rt_format(status, sizeof(status), "Loading style sheet %d...", sheets + 1);
					set_status(status);
					response_t r;
					if (http_fetch(absolute, 0, &r, error, sizeof(error), 1, 2 * 1024 * 1024)) {
						if (r.status < 400 && r.body.length) css_add_sheet(r.body.data, r.body.length);
						response_free(&r);
					}
					sheets++;
					if (pump()) return;
				}
			}
		}
		p = tag_end;
	}
}

/* ── Elements ─────────────────────────────────────────────────────────── */

static int is_void(const char* tag) {
	static const char* k[] = { "br", "hr", "img", "input", "meta", "link", "wbr", "area", "base",
	                           "col", "embed", "source", "track", "param", "keygen" };
	for (unsigned i = 0; i < sizeof(k) / sizeof(k[0]); i++) if (!strcmp(tag, k[i])) return 1;
	return 0;
}

static int is_block_tag(const char* tag) {
	static const char* k[] = {
		"p", "div", "section", "article", "header", "footer", "nav", "main", "aside", "form",
		"figure", "figcaption", "address", "center", "details", "summary", "fieldset", "table",
		"caption", "dl", "dt", "dd", "ul", "ol", "menu", "li", "blockquote", "pre", "h1", "h2", "h3",
		"h4", "h5", "h6", "tr", "hr", "body", "html", "legend", "noscript", "hgroup", "search"
	};
	for (unsigned i = 0; i < sizeof(k) / sizeof(k[0]); i++) if (!strcmp(tag, k[i])) return 1;
	return 0;
}

/* The nearest open element of this kind, not looking past any element
 * named in stop_at (" ul ol table ") */
static open_t* nearest(const char* tag, const char* stop_at) {
	for (int i = g_depth - 1; i >= 0; i--) {
		if (!strcmp(g_stack[i].tag, tag)) return &g_stack[i];
		if (stop_at) {
			char key[20];
			rt_format(key, sizeof(key), " %s ", g_stack[i].tag);
			if (strstr(stop_at, key)) return 0;
		}
	}
	return 0;
}

static void close_element_at(int index);

static void close_open(const char* tag, const char* stop_at) {
	open_t* o = nearest(tag, stop_at);
	if (o) close_element_at((int)(o - g_stack));
}

static field_t* new_field(int type, const char* name, const char* value) {
	if (g_field_index == g_field_size) {
		int size = g_field_size ? g_field_size * 2 : 16;
		field_t* bigger = (field_t*)realloc(g_fields, (size_t)size * sizeof(field_t));
		if (!bigger) return 0;
		g_fields = bigger;
		g_field_size = size;
	}
	field_t* f = &g_fields[g_field_index];
	int index = g_field_index++;
	/* A field the user already changed keeps its value through new layouts */
	if (index < g_field_count && f->changed && f->type == type && !strcmp(f->name, name)) {
		f->form = g_style.form;
		return f;
	}
	memset(f, 0, sizeof(*f));
	f->type = type;
	f->form = g_style.form;
	rt_copy(f->name, name, sizeof(f->name));
	rt_copy(f->value, value, sizeof(f->value));
	if (index >= g_field_count) g_field_count = index + 1;
	return f;
}

static void add_box(int kind, int w, int h, int field_index, const char* label, int font) {
	place(w);
	item_t* it = add_item(kind);
	if (!it) return;
	it->x = g_x; it->y = g_y; it->w = w; it->h = h;
	it->field = field_index;
	it->link = g_style.link;
	it->font = (uint8_t)font;
	if (label) it->text = add_text(label, (int)strlen(label));
	g_x += w;
	g_line_has = 1;
	g_space = 1;
}

static void image_element(const char* t, int n) {
	char src[URL_MAX], alt[200], value[32];
	src[0] = alt[0] = '\0';
	attribute(t, n, "src", src, sizeof(src));
	char lazy[URL_MAX];
	if ((!src[0] || starts_with_i(src, "data:image/gif") || starts_with_i(src, "data:image/svg")) &&
	    (attribute(t, n, "data-src", lazy, sizeof(lazy)) || attribute(t, n, "data-original", lazy, sizeof(lazy))) && lazy[0])
		rt_copy(src, lazy, sizeof(src));
	attribute(t, n, "alt", alt, sizeof(alt));
	int aw = attribute(t, n, "width", value, sizeof(value)) ? rt_atoi(value) : 0;
	int ah = attribute(t, n, "height", value, sizeof(value)) ? rt_atoi(value) : 0;
	if ((aw && aw < 4) || (ah && ah < 4)) return;                 /* tracking pixels */
	if (!src[0]) goto show_alt;
	char absolute[URL_MAX];
	resolve_url(g_base, src, absolute, sizeof(absolute));
	if (!starts_with_i(absolute, "http") || ends_with_i(absolute, ".svg") || find_i(absolute, ".svg?")) goto show_alt;
	image_t* img = image_want(absolute);
	if (!img) goto show_alt;
	int room = g_right - left();
	if (img->state == 1) {
		int w = aw, h = ah;
		if (!w && !h) { w = img->w; h = img->h; }
		else if (!w) w = img->w * h / (img->h ? img->h : 1);
		else if (!h) h = img->h * w / (img->w ? img->w : 1);
		if (w > room) { h = h * room / w; w = room; }
		if (w < 1 || h < 1) return;
		place(w);
		item_t* it = add_item(ITEM_IMAGE);
		if (!it) return;
		it->x = g_x; it->y = g_y; it->w = w; it->h = h;
		it->image = img;
		it->link = g_style.link;
		g_x += w;
		g_line_has = 1;
		g_space = 0;
		return;
	}
	if (img->state == 0 && aw > 0 && ah > 0) {
		int w = aw, h = ah;
		if (w > room) { h = h * room / w; w = room; }
		add_box(ITEM_BOX, w, h, -1, 0, RITOS_FONT_SMALL);
		return;
	}
show_alt:
	if (alt[0] && !g_style.hidden) {
		style_t saved = g_style;
		g_style.color = c_muted;
		g_style.color_set = 1;
		g_style.size = 0;
		emit_text(alt, (int)strlen(alt));
		g_style = saved;
		g_space = 1;
	}
}

static void input_element(const char* t, int n) {
	char type[24] = "text", name[64] = "", value[512] = "", placeholder[120] = "";
	attribute(t, n, "type", type, sizeof(type));
	attribute(t, n, "name", name, sizeof(name));
	attribute(t, n, "value", value, sizeof(value));
	attribute(t, n, "placeholder", placeholder, sizeof(placeholder));
	char dummy[4];
	int checked = attribute(t, n, "checked", dummy, sizeof(dummy));
	if (same_i(type, "hidden")) { new_field(FIELD_HIDDEN, name, value); return; }
	if (g_style.hidden) return;
	if (same_i(type, "submit") || same_i(type, "button") || same_i(type, "image") || same_i(type, "reset")) {
		if (!value[0]) rt_copy(value, same_i(type, "reset") ? "Reset" : "Submit", sizeof(value));
		field_t* f = new_field(FIELD_SUBMIT, name, value);
		if (!f) return;
		rt_copy(f->label, value, sizeof(f->label));
		int w = gfx_text_width(f->label, RITOS_FONT_BODY) + 28;
		add_box(ITEM_BUTTON, w, 32, g_field_index - 1, f->label, RITOS_FONT_BODY);
		return;
	}
	if (same_i(type, "checkbox") || same_i(type, "radio")) {
		field_t* f = new_field(same_i(type, "radio") ? FIELD_RADIO : FIELD_CHECKBOX, name, value[0] ? value : "on");
		if (!f) return;
		if (!f->changed) f->checked = checked;
		add_box(ITEM_FIELD, 18, 18, g_field_index - 1, 0, RITOS_FONT_BODY);
		return;
	}
	if (same_i(type, "file") || same_i(type, "color") || same_i(type, "range")) return;
	field_t* f = new_field(same_i(type, "password") ? FIELD_PASSWORD : FIELD_TEXT, name, value);
	if (!f) return;
	rt_copy(f->label, placeholder, sizeof(f->label));
	int size = attribute(t, n, "size", dummy, sizeof(dummy)) ? rt_atoi(dummy) : 0;
	int w = size > 0 ? size * 9 + 16 : 240;
	if (w < 120) w = 120;
	if (w > 420) w = 420;
	if (w > g_right - left()) w = g_right - left();
	add_box(ITEM_FIELD, w, 32, g_field_index - 1, 0, RITOS_FONT_BODY);
}

static void open_element(const char* tag, const char* t, int n) {
	/* Elements an earlier one ends without saying so */
	if (is_block_tag(tag) && strcmp(tag, "li") && strcmp(tag, "dd") && strcmp(tag, "dt") && strcmp(tag, "tr"))
		close_open("p", " div section article table ul ol li td th body ");
	if (!strcmp(tag, "li")) close_open("li", " ul ol menu ");
	if (!strcmp(tag, "dt") || !strcmp(tag, "dd")) { close_open("dt", " dl "); close_open("dd", " dl "); }
	if (!strcmp(tag, "tr")) close_open("tr", " table ");
	if (!strcmp(tag, "td") || !strcmp(tag, "th")) { close_open("td", " tr table "); close_open("th", " tr table "); }
	if (!strcmp(tag, "option")) close_open("option", " select ");

	char id[48] = "", classes[160] = "", inline_style[600] = "";
	attribute(t, n, "id", id, sizeof(id));
	attribute(t, n, "class", classes, sizeof(classes));
	int has_style = attribute(t, n, "style", inline_style, sizeof(inline_style));

	/* Style: the element's own kind, the style sheets, its style attribute */
	style_t s = g_style;
	css_style_t c;
	memset(&c, 0, sizeof(c));
	if (!strcmp(tag, "b") || !strcmp(tag, "strong") || !strcmp(tag, "th") || !strcmp(tag, "dt") ||
	    !strcmp(tag, "summary") || !strcmp(tag, "legend")) s.bold = 1;
	if (tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6' && !tag[2]) {
		s.bold = 1;
		s.size = tag[1] == '1' ? 3 : tag[1] == '2' ? 2 : 1;
	}
	if (!strcmp(tag, "small") || !strcmp(tag, "sub") || !strcmp(tag, "sup") || !strcmp(tag, "figcaption")) s.size = 0;
	if (!strcmp(tag, "code") || !strcmp(tag, "tt") || !strcmp(tag, "kbd") || !strcmp(tag, "samp") || !strcmp(tag, "pre")) s.mono = 1;
	if (!strcmp(tag, "pre") || !strcmp(tag, "listing") || !strcmp(tag, "xmp")) s.pre = 1;
	if (!strcmp(tag, "u") || !strcmp(tag, "ins")) s.underline = 1;
	if (!strcmp(tag, "center")) s.align = 1;
	if (!strcmp(tag, "a")) s.color_set = 0;          /* links have their own colour */
	if (!strcmp(tag, "th")) s.align = 1;

	open_t* parent = g_depth ? &g_stack[g_depth - 1] : 0;
	css_element_t e = { tag, id, classes, parent ? &parent->css : 0 };
	css_apply(&e, &c);
	if (has_style) css_apply_inline(inline_style, &c);
	if (c.set & CSS_COLOR) { s.color = c.color; s.color_set = 1; }
	if (c.set & CSS_BOLD) s.bold = c.bold;
	if (c.set & CSS_SIZE) s.size = c.size;
	if (c.set & CSS_MONO) s.mono = c.mono;
	if (c.set & CSS_ALIGN) s.align = c.align;
	if (c.set & CSS_PRE) s.pre = c.pre;
	if (c.set & CSS_UNDERLINE) s.underline = c.underline;
	if ((c.set & CSS_HIDDEN) && c.hidden && strcmp(tag, "body") && strcmp(tag, "html") && strcmp(tag, "main")) s.hidden = 1;
	char dummy[4];
	if (attribute(t, n, "hidden", dummy, sizeof(dummy))) s.hidden = 1;
	int block = is_block_tag(tag);
	if (c.set & CSS_BLOCK) block = c.block;
	/* Items of a row (flex) container: links, buttons, list items side by side */
	int in_row = parent && parent->flex_row && !s.pre &&
	             (!strcmp(tag, "a") || !strcmp(tag, "span") || !strcmp(tag, "li") || !strcmp(tag, "button") ||
	              !strcmp(tag, "img") || !strcmp(tag, "label") || !strcmp(tag, "small") || !strcmp(tag, "strong"));
	if (in_row) { block = 0; if (g_line_has) { g_x += 16; g_space = 0; } }
	if (!strcmp(tag, "li") && (c.set & CSS_LIST_NONE)) s.list_none = c.list_none;
	if ((!strcmp(tag, "ul") || !strcmp(tag, "ol")) && (c.set & CSS_LIST_NONE)) s.list_none = c.list_none;

	int was_hidden = g_style.hidden;

	if (is_void(tag)) {
		style_t saved = g_style;
		g_style = s;
		if (!s.hidden || !strcmp(tag, "input")) {
			if (!strcmp(tag, "br")) {
				if (!s.hidden) { if (g_line_has) new_line(0); else { start_content(); new_line(1); } }
			} else if (!strcmp(tag, "hr") && !s.hidden) {
				block_gap(10);
				start_content();
				item_t* it = add_item(ITEM_RULE);
				if (it) { it->x = left(); it->y = g_y; it->w = g_right - left(); it->h = 1; it->color = c_rule; }
				g_y += 1;
				block_gap(10);
			} else if (!strcmp(tag, "img")) image_element(t, n);
			else if (!strcmp(tag, "input")) input_element(t, n);
		}
		g_style = saved;
		return;
	}

	if (g_depth == DEPTH) return;
	open_t* o = &g_stack[g_depth++];
	memset(o, 0, sizeof(*o));
	rt_copy(o->tag, tag, sizeof(o->tag));
	rt_copy(o->id, id, sizeof(o->id));
	rt_copy(o->classes, classes, sizeof(o->classes));
	o->css.tag = o->tag;
	o->css.id = o->id;
	o->css.classes = o->classes;
	o->css.parent = parent ? &parent->css : 0;
	o->saved = g_style;
	o->block = block;
	o->flex_row = (c.set & CSS_FLEX) && c.flex && !((c.set & CSS_FLEX_DIR) && c.flex_column);
	g_style = s;
	if (s.hidden) { if (!was_hidden && block) block_gap(0); return; }

	/* What the element does to the flow */
	int gap = 0;
	if (!strcmp(tag, "p")) gap = 12;
	else if (tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6' && !tag[2]) gap = tag[1] <= '2' ? 22 : 16;
	else if (!strcmp(tag, "ul") || !strcmp(tag, "ol") || !strcmp(tag, "menu") || !strcmp(tag, "dl")) gap = nearest("li", 0) ? 2 : 8;
	else if (!strcmp(tag, "blockquote") || !strcmp(tag, "pre") || !strcmp(tag, "table") || !strcmp(tag, "figure")) gap = 10;
	else if (!strcmp(tag, "li") || !strcmp(tag, "tr") || !strcmp(tag, "dt")) gap = 3;
	o->gap_after = gap > 10 ? gap / 2 : gap;
	if (block) block_gap(gap);

	if (!strcmp(tag, "ul") || !strcmp(tag, "ol") || !strcmp(tag, "menu")) {
		o->list_ordered = tag[0] == 'o';
		if (!s.list_none) g_style.indent += 28;
		else g_style.indent += 0;
	} else if (!strcmp(tag, "blockquote")) {
		g_style.indent += 24;
		if (!g_style.color_set) { g_style.color = c_muted; g_style.color_set = 1; }
	} else if (!strcmp(tag, "dd")) {
		g_style.indent += 24;
	} else if (!strcmp(tag, "li") && !in_row) {
		open_t* list = nearest("ul", 0);
		open_t* ordered = nearest("ol", 0);
		if (ordered && (!list || ordered > list)) list = ordered;
		if (!list) list = nearest("menu", 0);
		if (!g_style.list_none) {
			start_content();
			int font = font_of(&g_style);
			if (list && list->list_ordered) {
				char number[16];
				rt_format(number, sizeof(number), "%d.", ++list->list_number);
				item_t* it = add_item(ITEM_TEXT);
				if (it) {
					it->w = gfx_text_width(number, font);
					it->x = left() - it->w - 8;
					it->h = gfx_font_height(font);
					it->font = (uint8_t)font;
					it->color = c_muted;
					it->text = add_text(number, (int)strlen(number));
				}
			} else {
				item_t* it = add_item(ITEM_BULLET);
				if (it) { it->x = left() - 14; it->w = it->h = 5; it->color = c_muted; }
			}
			g_line_has = 1;
		}
	} else if (!strcmp(tag, "td") || !strcmp(tag, "th")) {
		if (g_line_has) { g_x += 24; g_space = 0; }
	} else if (!strcmp(tag, "a")) {
		char href[URL_MAX];
		if (attribute(t, n, "href", href, sizeof(href)) && href[0] && href[0] != '#' &&
		    !starts_with_i(href, "javascript:")) {
			char absolute[URL_MAX];
			resolve_url(g_base, href, absolute, sizeof(absolute));
			g_style.link = add_link(absolute);
		}
	} else if (!strcmp(tag, "form")) {
		if (g_form_count == g_form_size) {
			int size = g_form_size ? g_form_size * 2 : 8;
			form_t* bigger = (form_t*)realloc(g_forms, (size_t)size * sizeof(form_t));
			if (bigger) { g_forms = bigger; g_form_size = size; }
		}
		if (g_form_count < g_form_size) {
			form_t* f = &g_forms[g_form_count];
			char action[URL_MAX] = "", method[16] = "";
			attribute(t, n, "action", action, sizeof(action));
			attribute(t, n, "method", method, sizeof(method));
			resolve_url(g_base, action[0] ? action : g_base, f->action, sizeof(f->action));
			f->post = same_i(method, "post");
			g_style.form = g_form_count++;
		}
	} else if (!strcmp(tag, "select")) {
		char name[64] = "";
		attribute(t, n, "name", name, sizeof(name));
		field_t* f = new_field(FIELD_SELECT, name, "");
		if (f && !f->changed) f->label[0] = '\0';
		g_style.in_select = g_field_index;          /* 1 + the field's index */
	} else if (!strcmp(tag, "option") && g_style.in_select) {
		field_t* f = &g_fields[g_style.in_select - 1];
		char value[512], dummy2[4];
		int has_value = attribute(t, n, "value", value, sizeof(value));
		int selected = attribute(t, n, "selected", dummy2, sizeof(dummy2));
		if (!f->changed && (selected || !f->label[0])) {
			g_capture.length = 0;
			g_capturing = 1;
			o->list_number = has_value ? 1 : 0;
			rt_copy(f->value, has_value ? value : "", sizeof(f->value));
			o->list_ordered = 2;                    /* this option names the field */
		}
	} else if (!strcmp(tag, "button") || !strcmp(tag, "textarea")) {
		g_capture.length = 0;
		g_capturing = 1;
		if (!strcmp(tag, "textarea")) {
			char name[64] = "";
			attribute(t, n, "name", name, sizeof(name));
			o->list_number = g_field_index;
			new_field(FIELD_TEXTAREA, name, "");
		} else {
			char name[64] = "", value[256] = "", type[16] = "";
			attribute(t, n, "name", name, sizeof(name));
			attribute(t, n, "value", value, sizeof(value));
			attribute(t, n, "type", type, sizeof(type));
			o->list_number = g_field_index;
			field_t* f = new_field(FIELD_SUBMIT, name, value);
			if (f && same_i(type, "button")) f->type = FIELD_HIDDEN;   /* script buttons do nothing here */
		}
	}
}

static void close_element_at(int index) {
	while (g_depth > index) {
		open_t* o = &g_stack[g_depth - 1];
		int hidden = g_style.hidden;
		if (!strcmp(o->tag, "button") && g_capturing) {
			g_capturing = 0;
			field_t* f = &g_fields[o->list_number];
			char label[64];
			int m = 0;
			for (int i = 0; i < g_capture.length && m < 60; i++) {
				char c = is_space(g_capture.data[i]) ? ' ' : g_capture.data[i];
				if (c == ' ' && (m == 0 || label[m - 1] == ' ')) continue;
				label[m++] = c;
			}
			while (m && label[m - 1] == ' ') m--;
			label[m] = '\0';
			char* decoded = (char*)malloc(256);
			if (decoded) { decode_text(label, m, decoded); rt_copy(label, decoded, sizeof(label)); free(decoded); }
			if (!label[0]) rt_copy(label, "Button", sizeof(label));
			rt_copy(f->label, label, sizeof(f->label));
			if (!hidden && f->type == FIELD_SUBMIT) {
				int w = gfx_text_width(label, RITOS_FONT_BODY) + 28;
				add_box(ITEM_BUTTON, w, 32, o->list_number, label, RITOS_FONT_BODY);
			}
		} else if (!strcmp(o->tag, "textarea") && g_capturing) {
			g_capturing = 0;
			field_t* f = &g_fields[o->list_number];
			if (!f->changed) {
				char* decoded = (char*)malloc((size_t)g_capture.length * 4 + 8);
				if (decoded) { decode_text(g_capture.data ? g_capture.data : "", g_capture.length, decoded); rt_copy(f->value, decoded, sizeof(f->value)); free(decoded); }
			}
			if (!hidden) {
				int w = g_right - left();
				if (w > 480) w = 480;
				add_box(ITEM_FIELD, w, 72, o->list_number, 0, RITOS_FONT_BODY);
			}
		} else if (!strcmp(o->tag, "option") && o->list_ordered == 2 && g_capturing) {
			g_capturing = 0;
			field_t* f = &g_fields[g_style.in_select - 1];
			char label[64];
			int m = 0;
			for (int i = 0; i < g_capture.length && m < 60; i++) {
				char c = is_space(g_capture.data[i]) ? ' ' : g_capture.data[i];
				if (c == ' ' && (m == 0 || label[m - 1] == ' ')) continue;
				label[m++] = c;
			}
			while (m && label[m - 1] == ' ') m--;
			label[m] = '\0';
			rt_copy(f->label, label, sizeof(f->label));
			if (!o->list_number) rt_copy(f->value, label, sizeof(f->value));
		} else if (!strcmp(o->tag, "select") && !hidden) {
			field_t* f = &g_fields[g_style.in_select - 1];
			int w = gfx_text_width(f->label, RITOS_FONT_BODY) + 40;
			if (w < 100) w = 100;
			if (w > g_right - left()) w = g_right - left();
			g_style.in_select = 0;
			add_box(ITEM_FIELD, w, 32, (int)(f - g_fields), f->label, RITOS_FONT_BODY);
		}
		g_style = o->saved;
		if (!hidden && o->block) block_gap(o->gap_after);
		if (!strcmp(o->tag, "td") || !strcmp(o->tag, "th")) g_space = 1;
		g_depth--;
	}
}

static void close_element(const char* tag) {
	for (int i = g_depth - 1; i >= 0; i--) {
		if (!strcmp(g_stack[i].tag, tag)) { close_element_at(i); return; }
		/* do not close past a table or list for a stray cell or item */
		if ((!strcmp(tag, "td") || !strcmp(tag, "th") || !strcmp(tag, "tr")) && !strcmp(g_stack[i].tag, "table")) return;
		if (!strcmp(tag, "li") && (!strcmp(g_stack[i].tag, "ul") || !strcmp(g_stack[i].tag, "ol"))) return;
	}
}

/* ── The page ─────────────────────────────────────────────────────────── */

static void layout_html(const char* html, int length) {
	const char* end = html + length;
	int i = 0;
	while (i < length) {
		if (html[i] != '<') {
			int j = i;
			while (j < length && html[j] != '<') j++;
			text_run(html + i, j - i);
			i = j;
			continue;
		}
		if (i + 3 < length && html[i + 1] == '!' && html[i + 2] == '-' && html[i + 3] == '-') {
			const char* close = strstr(html + i + 4, "-->");
			i = close ? (int)(close - html) + 3 : length;
			continue;
		}
		int j = i + 1;
		if (j < length && (html[j] == '!' || html[j] == '?')) {
			while (j < length && html[j] != '>') j++;
			i = j + 1;
			continue;
		}
		int closing = j < length && html[j] == '/';
		if (closing) j++;
		if (j >= length || !((html[j] >= 'a' && html[j] <= 'z') || (html[j] >= 'A' && html[j] <= 'Z'))) {
			text_run(html + i, 1);
			i++;
			continue;
		}
		char tag[16];
		int l = 0;
		while (j < length && l < 15 && !is_space(html[j]) && html[j] != '>' && html[j] != '/') tag[l++] = lower(html[j++]);
		tag[l] = '\0';
		while (j < length && !is_space(html[j]) && html[j] != '>' && html[j] != '/') j++;
		int attributes = j;
		char quote = 0;
		while (j < length) {
			if (quote) { if (html[j] == quote) quote = 0; }
			else if (html[j] == '"' || html[j] == '\'') quote = html[j];
			else if (html[j] == '>') break;
			j++;
		}
		int attributes_length = j - attributes;
		int next = j + 1;
		if (closing) {
			close_element(tag);
		} else if (!strcmp(tag, "script") || !strcmp(tag, "style") || !strcmp(tag, "title") ||
		           !strcmp(tag, "template") || !strcmp(tag, "svg") || !strcmp(tag, "math") ||
		           !strcmp(tag, "iframe") || !strcmp(tag, "object") || !strcmp(tag, "canvas") ||
		           !strcmp(tag, "video") || !strcmp(tag, "audio")) {
			/* Content that is not shown: skip to the end of the element */
			if (attributes_length > 0 && html[j - 1] == '/') { i = next; continue; }
			const char* close = find_close_tag(html + next, end, tag);
			next = close ? (int)(close - html) : length;
			if (close) {
				while (next < length && html[next] != '>') next++;
				next++;
			}
		} else if (!strcmp(tag, "textarea")) {
			open_element(tag, html + attributes, attributes_length);
			const char* close = find_close_tag(html + next, end, tag);
			int stop = close ? (int)(close - html) : length;
			if (g_capturing) buffer_add(&g_capture, html + next, stop - next);
			close_element(tag);
			next = stop;
			while (next < length && html[next] != '>') next++;
			next++;
		} else {
			open_element(tag, html + attributes, attributes_length);
		}
		i = next;
	}
	close_element_at(0);
}

void layout_page(const char* source, int length, int is_html, int width, int dark) {
	colours(dark);
	g_item_count = 0;
	g_link_count = 0;
	g_pool.length = 0;
	g_field_index = 0;
	g_form_count = 0;
	g_depth = 0;
	g_capturing = 0;
	memset(&g_style, 0, sizeof(g_style));
	g_style.size = 1;
	g_style.link = -1;
	g_style.form = -1;
	g_width = width;
	int content = width - 48;
	if (content > 900) content = 900;
	g_left_base = (width - content) / 2;
	g_right = g_left_base + content;
	g_y = 22;
	g_x = g_left_base;
	g_line_has = 0;
	g_line_first = 0;
	g_gap = 0;
	g_space = 0;
	g_cell = 0;
	if (is_html) {
		layout_html(source ? source : "", length);
	} else {
		g_style.pre = 1;
		g_style.mono = 1;
		text_run(source ? source : "", length);
	}
	new_line(0);
	g_page_height = g_y + 40;
	(void)g_cell;
	(void)g_width;
}
