// SPDX-License-Identifier: GPL-2.0-only
/*
 * Style sheets for the Browser.
 *
 * Rules come from <style> elements and linked style sheets. Selectors with
 * type, class, id and universal parts joined by descendant or child
 * combinators are matched; rules with pseudo-classes, attribute selectors
 * or sibling combinators are left out. The properties the layout uses are
 * colour, weight, size, family (monospace), display/visibility (none),
 * text-align, white-space (pre), list-style (none) and text-decoration.
 * @media blocks for print or small screens are skipped.
 */
#include "browser.h"

#define MAX_RULES    6000
#define MAX_PARTS    6

typedef struct {
	char tag[16];
	char id[40];
	char classes[3][40];
	int  class_count;
	int  any;                /* "*" or no type part */
} compound_t;

typedef struct {
	compound_t parts[MAX_PARTS];     /* outermost first */
	int        count;
	int        specificity;
	int        order;
	uint32_t   key;                  /* hash of the rightmost part's id/class/tag */
	css_style_t style;
} rule_t;

static rule_t* g_rules;
static int g_rule_count, g_rule_size, g_order;

void css_reset(void) {
	free(g_rules);
	g_rules = 0;
	g_rule_count = g_rule_size = g_order = 0;
}

int css_rule_count(void) { return g_rule_count; }

static uint32_t hash(const char* s) {
	uint32_t h = 2166136261u;
	while (*s) { h ^= (uint8_t)lower(*s++); h *= 16777619u; }
	return h ? h : 1;
}

/* ── Values ───────────────────────────────────────────────────────────── */

static const struct { const char* name; uint32_t rgb; } k_colors[] = {
	{ "black", 0x000000 }, { "white", 0xFFFFFF }, { "red", 0xFF0000 }, { "green", 0x008000 },
	{ "blue", 0x0000FF }, { "yellow", 0xFFFF00 }, { "gray", 0x808080 }, { "grey", 0x808080 },
	{ "silver", 0xC0C0C0 }, { "maroon", 0x800000 }, { "purple", 0x800080 }, { "fuchsia", 0xFF00FF },
	{ "lime", 0x00FF00 }, { "olive", 0x808000 }, { "navy", 0x000080 }, { "teal", 0x008080 },
	{ "aqua", 0x00FFFF }, { "orange", 0xFFA500 }, { "darkred", 0x8B0000 }, { "darkgreen", 0x006400 },
	{ "darkblue", 0x00008B }, { "darkgray", 0xA9A9A9 }, { "darkgrey", 0xA9A9A9 }, { "dimgray", 0x696969 },
	{ "lightgray", 0xD3D3D3 }, { "lightgrey", 0xD3D3D3 }, { "brown", 0xA52A2A }, { "crimson", 0xDC143C },
	{ "gold", 0xFFD700 }, { "indigo", 0x4B0082 }, { "pink", 0xFFC0CB }, { "royalblue", 0x4169E1 },
	{ "steelblue", 0x4682B4 }, { "slategray", 0x708090 }, { "tomato", 0xFF6347 }, { "violet", 0xEE82EE },
	{ "firebrick", 0xB22222 }, { "seagreen", 0x2E8B57 }, { "darkorange", 0xFF8C00 }, { "midnightblue", 0x191970 },
};

static int hex_digit(char c) {
	c = lower(c);
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	return -1;
}

int css_parse_color(const char* t, uint32_t* out) {
	while (is_space(*t)) t++;
	if (t[0] == '#') {
		int d[8], n = 0;
		for (const char* p = t + 1; n < 8; p++) { int v = hex_digit(*p); if (v < 0) break; d[n++] = v; }
		if (n == 3 || n == 4) { *out = 0xFF000000u | (uint32_t)(d[0] * 17) << 16 | (uint32_t)(d[1] * 17) << 8 | (uint32_t)(d[2] * 17); return 1; }
		if (n == 6 || n == 8) {
			*out = 0xFF000000u | (uint32_t)(d[0] * 16 + d[1]) << 16 | (uint32_t)(d[2] * 16 + d[3]) << 8 | (uint32_t)(d[4] * 16 + d[5]);
			return 1;
		}
		return 0;
	}
	if (starts_with_i(t, "rgb")) {
		const char* p = strchr(t, '(');
		if (!p) return 0;
		int v[3];
		p++;
		for (int i = 0; i < 3; i++) {
			while (is_space(*p) || *p == ',') p++;
			v[i] = rt_atoi(p);
			while ((*p >= '0' && *p <= '9') || *p == '.') p++;
			if (*p == '%') { v[i] = v[i] * 255 / 100; p++; }
			if (v[i] < 0) v[i] = 0;
			if (v[i] > 255) v[i] = 255;
		}
		*out = 0xFF000000u | (uint32_t)v[0] << 16 | (uint32_t)v[1] << 8 | (uint32_t)v[2];
		return 1;
	}
	for (unsigned i = 0; i < sizeof(k_colors) / sizeof(k_colors[0]); i++) {
		size_t l = strlen(k_colors[i].name);
		if (starts_with_i(t, k_colors[i].name) && !((t[l] >= 'a' && t[l] <= 'z') || (t[l] >= 'A' && t[l] <= 'Z'))) {
			*out = 0xFF000000u | k_colors[i].rgb;
			return 1;
		}
	}
	return 0;
}

/* Font size in pixels (16 for 1em) */
static int size_pixels(const char* v) {
	while (is_space(*v)) v++;
	if (starts_with_i(v, "xx-large")) return 32;
	if (starts_with_i(v, "x-large")) return 24;
	if (starts_with_i(v, "large")) return 19;
	if (starts_with_i(v, "medium")) return 16;
	if (starts_with_i(v, "x-small") || starts_with_i(v, "xx-small")) return 10;
	if (starts_with_i(v, "small")) return 13;
	if (starts_with_i(v, "smaller")) return 13;
	if (starts_with_i(v, "larger")) return 19;
	int whole = 0, tenths = 0, digits = 0;
	const char* p = v;
	while (*p >= '0' && *p <= '9') { whole = whole * 10 + (*p++ - '0'); digits++; }
	if (*p == '.') { p++; if (*p >= '0' && *p <= '9') tenths = *p - '0'; while (*p >= '0' && *p <= '9') p++; }
	if (!digits && !tenths) return 0;
	int x10 = whole * 10 + tenths;
	if (starts_with_i(p, "px")) return x10 / 10;
	if (starts_with_i(p, "pt")) return x10 * 4 / 30;
	if (starts_with_i(p, "rem") || starts_with_i(p, "em")) return x10 * 16 / 10;
	if (*p == '%') return x10 * 16 / 1000;
	return 0;
}

static int size_level(int px) {
	if (px <= 0) return -1;
	if (px >= 30) return 4;
	if (px >= 21) return 3;
	if (px >= 17) return 2;
	if (px <= 13) return 0;
	return 1;
}

static void declaration(const char* name, int name_length, const char* value, css_style_t* s) {
	char n[32];
	if (name_length >= (int)sizeof(n)) return;
	for (int i = 0; i < name_length; i++) n[i] = lower(name[i]);
	n[name_length] = '\0';
	while (is_space(*value)) value++;
	if (find_i(value, "var(") || find_i(value, "calc(") || find_i(value, "inherit") || find_i(value, "initial") ||
	    find_i(value, "unset") || find_i(value, "currentcolor")) return;     /* values computed elsewhere */
	if (!strcmp(n, "color")) {
		uint32_t c;
		if (css_parse_color(value, &c)) { s->color = c; s->set |= CSS_COLOR; }
	} else if (!strcmp(n, "font-weight")) {
		int w = rt_atoi(value);
		s->bold = starts_with_i(value, "bold") || starts_with_i(value, "bolder") || w >= 600;
		s->set |= CSS_BOLD;
	} else if (!strcmp(n, "font-size")) {
		int level = size_level(size_pixels(value));
		if (level >= 0) { s->size = level; s->set |= CSS_SIZE; }
	} else if (!strcmp(n, "font-family")) {
		s->mono = find_i(value, "mono") != 0 || find_i(value, "courier") != 0 || find_i(value, "consolas") != 0;
		s->set |= CSS_MONO;
	} else if (!strcmp(n, "font")) {
		if (find_i(value, "bold")) { s->bold = 1; s->set |= CSS_BOLD; }
		if (find_i(value, "monospace")) { s->mono = 1; s->set |= CSS_MONO; }
	} else if (!strcmp(n, "display")) {
		if (starts_with_i(value, "none")) { s->hidden = 1; s->set |= CSS_HIDDEN; }
		else {
			s->hidden = 0; s->set |= CSS_HIDDEN;
			s->block = starts_with_i(value, "block") || starts_with_i(value, "flex") ||
			           starts_with_i(value, "grid") || starts_with_i(value, "list-item") ||
			           starts_with_i(value, "table");
			s->set |= CSS_BLOCK;
			s->flex = starts_with_i(value, "flex") || starts_with_i(value, "inline-flex");
			s->set |= CSS_FLEX;
		}
	} else if (!strcmp(n, "visibility")) {
		if (starts_with_i(value, "hidden") || starts_with_i(value, "collapse")) { s->hidden = 1; s->set |= CSS_HIDDEN; }
	} else if (!strcmp(n, "text-align")) {
		s->align = starts_with_i(value, "center") ? 1 : (starts_with_i(value, "right") || starts_with_i(value, "end")) ? 2 : 0;
		s->set |= CSS_ALIGN;
	} else if (!strcmp(n, "white-space")) {
		s->pre = starts_with_i(value, "pre") && !starts_with_i(value, "pre-line");
		s->set |= CSS_PRE;
	} else if (!strcmp(n, "list-style") || !strcmp(n, "list-style-type")) {
		s->list_none = starts_with_i(value, "none");
		s->set |= CSS_LIST_NONE;
	} else if (!strcmp(n, "flex-direction") || !strcmp(n, "flex-flow")) {
		s->flex_column = starts_with_i(value, "column");
		s->set |= CSS_FLEX_DIR;
	} else if (!strcmp(n, "text-decoration") || !strcmp(n, "text-decoration-line")) {
		s->underline = find_i(value, "underline") != 0;
		s->set |= CSS_UNDERLINE;
	}
}

/* Declarations "a: b; c: d" (ends at '}' or the end) */
static void declarations(const char* p, const char* end, css_style_t* s) {
	while (p < end) {
		while (p < end && (is_space(*p) || *p == ';')) p++;
		const char* name = p;
		while (p < end && *p != ':' && *p != ';') p++;
		if (p >= end || *p != ':') { while (p < end && *p != ';') p++; continue; }
		int name_length = (int)(p - name);
		while (name_length > 0 && is_space(name[name_length - 1])) name_length--;
		p++;
		char value[160];
		int v = 0;
		int depth = 0;
		while (p < end && (*p != ';' || depth)) {
			if (*p == '(') depth++;
			if (*p == ')' && depth) depth--;
			if (v < (int)sizeof(value) - 1) value[v++] = *p;
			p++;
		}
		value[v] = '\0';
		char* important = find_i(value, "!important");
		if (important) *important = '\0';
		declaration(name, name_length, value, s);
	}
}

void css_apply_inline(const char* text, css_style_t* out) {
	css_style_t s;
	memset(&s, 0, sizeof(s));
	declarations(text, text + strlen(text), &s);
	/* later values win */
	if (s.set & CSS_COLOR) out->color = s.color;
	if (s.set & CSS_BOLD) out->bold = s.bold;
	if (s.set & CSS_SIZE) out->size = s.size;
	if (s.set & CSS_MONO) out->mono = s.mono;
	if (s.set & CSS_HIDDEN) out->hidden = s.hidden;
	if (s.set & CSS_ALIGN) out->align = s.align;
	if (s.set & CSS_PRE) out->pre = s.pre;
	if (s.set & CSS_LIST_NONE) out->list_none = s.list_none;
	if (s.set & CSS_BLOCK) out->block = s.block;
	if (s.set & CSS_UNDERLINE) out->underline = s.underline;
	if (s.set & CSS_FLEX) out->flex = s.flex;
	if (s.set & CSS_FLEX_DIR) out->flex_column = s.flex_column;
	out->set |= s.set;
}

/* ── Selectors ────────────────────────────────────────────────────────── */

static int name_char(char c) {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
	       (unsigned char)c >= 0x80;
}

/* One selector (no commas) into a rule; 0 if it uses unsupported parts */
static int parse_selector(const char* p, const char* end, rule_t* r) {
	r->count = 0;
	r->specificity = 0;
	while (p < end) {
		while (p < end && (is_space(*p) || *p == '>')) p++;
		if (p >= end) break;
		if (*p == '+' || *p == '~' || *p == '[' || *p == ':') return 0;
		if (r->count == MAX_PARTS) return 0;
		compound_t* c = &r->parts[r->count++];
		memset(c, 0, sizeof(*c));
		c->any = 1;
		while (p < end && !is_space(*p) && *p != '>') {
			if (*p == '*') { p++; continue; }
			if (*p == ':' || *p == '[' || *p == '+' || *p == '~') return 0;
			char kind = 0;
			if (*p == '.' || *p == '#') kind = *p++;
			char name[40];
			int n = 0;
			while (p < end && name_char(*p)) { if (n < 39) name[n++] = lower(*p); p++; }
			name[n] = '\0';
			if (!n) return 0;
			if (kind == '.') {
				if (c->class_count < 3) rt_copy(c->classes[c->class_count++], name, 40);
				r->specificity += 10;
			} else if (kind == '#') {
				rt_copy(c->id, name, sizeof(c->id));
				r->specificity += 100;
			} else {
				rt_copy(c->tag, name, sizeof(c->tag));
				c->any = 0;
				r->specificity += 1;
			}
		}
	}
	if (!r->count) return 0;
	compound_t* last = &r->parts[r->count - 1];
	r->key = last->id[0] ? hash(last->id) : last->class_count ? hash(last->classes[0]) :
	         last->any ? 0 : hash(last->tag);
	return 1;
}

static int has_class(const char* classes, const char* name) {
	if (!classes) return 0;
	size_t l = strlen(name);
	const char* p = classes;
	while (*p) {
		while (is_space(*p)) p++;
		const char* start = p;
		while (*p && !is_space(*p)) p++;
		if ((size_t)(p - start) == l) {
			size_t i = 0;
			while (i < l && lower(start[i]) == name[i]) i++;
			if (i == l) return 1;
		}
	}
	return 0;
}

static int compound_matches(const compound_t* c, const css_element_t* e) {
	if (!c->any && !same_i(c->tag, e->tag)) return 0;
	if (c->id[0] && (!e->id || !same_i(c->id, e->id))) return 0;
	for (int i = 0; i < c->class_count; i++) if (!has_class(e->classes, c->classes[i])) return 0;
	return 1;
}

static int rule_matches(const rule_t* r, const css_element_t* e) {
	if (!compound_matches(&r->parts[r->count - 1], e)) return 0;
	const css_element_t* a = e->parent;
	for (int i = r->count - 2; i >= 0; i--) {
		while (a && !compound_matches(&r->parts[i], a)) a = a->parent;
		if (!a) return 0;
		a = a->parent;
	}
	return 1;
}

/* ── Style sheets ─────────────────────────────────────────────────────── */

static void add_rules(const char* selectors, const char* selectors_end, const char* body, const char* body_end) {
	css_style_t style;
	memset(&style, 0, sizeof(style));
	declarations(body, body_end, &style);
	if (!style.set) return;
	const char* p = selectors;
	while (p < selectors_end) {
		const char* comma = p;
		int depth = 0;
		while (comma < selectors_end && (*comma != ',' || depth)) {
			if (*comma == '(') depth++;
			if (*comma == ')' && depth) depth--;
			comma++;
		}
		if (g_rule_count == g_rule_size) {
			if (g_rule_size >= MAX_RULES) return;
			int size = g_rule_size ? g_rule_size * 2 : 256;
			if (size > MAX_RULES) size = MAX_RULES;
			rule_t* bigger = (rule_t*)realloc(g_rules, (size_t)size * sizeof(rule_t));
			if (!bigger) return;
			g_rules = bigger;
			g_rule_size = size;
		}
		rule_t* r = &g_rules[g_rule_count];
		if (parse_selector(p, comma, r)) {
			r->style = style;
			r->order = g_order++;
			g_rule_count++;
		}
		p = comma + 1;
	}
}

static const char* skip_block(const char* p, const char* end) {
	int depth = 0;
	while (p < end) {
		if (*p == '{') depth++;
		else if (*p == '}') { if (--depth <= 0) return p + 1; }
		p++;
	}
	return end;
}

static void parse_sheet(const char* p, const char* end) {
	while (p < end) {
		while (p < end && is_space(*p)) p++;
		if (p + 1 < end && p[0] == '/' && p[1] == '*') {
			const char* close = p + 2;
			while (close + 1 < end && !(close[0] == '*' && close[1] == '/')) close++;
			p = close + 2;
			continue;
		}
		if (p >= end) break;
		if (*p == '@') {
			const char* brace = p;
			while (brace < end && *brace != '{' && *brace != ';') brace++;
			if (brace >= end) break;
			if (*brace == ';') { p = brace + 1; continue; }
			int media = starts_with_i(p, "@media");
			int usable = media;
			if (media) {
				for (const char* q = p; q < brace; q++)
					if (starts_with_i(q, "print") || starts_with_i(q, "max-width") || starts_with_i(q, "prefers-color-scheme"))
						usable = 0;
			}
			if (usable || starts_with_i(p, "@supports") || starts_with_i(p, "@layer")) {
				const char* block_end = skip_block(brace, end);
				parse_sheet(brace + 1, block_end - 1);
				p = block_end;
			} else {
				p = skip_block(brace, end);
			}
			continue;
		}
		const char* brace = p;
		while (brace < end && *brace != '{') brace++;
		if (brace >= end) break;
		const char* close = brace + 1;
		while (close < end && *close != '}') close++;
		add_rules(p, brace, brace + 1, close);
		p = close + 1;
	}
}

void css_add_sheet(const char* text, int length) {
	parse_sheet(text, text + length);
}

/* Matching rules in cascade order: specificity, then order */
void css_apply(const css_element_t* e, css_style_t* out) {
	static int matched[512];
	int count = 0;
	uint32_t keys[8];
	int key_count = 0;
	keys[key_count++] = 0;
	if (e->id && e->id[0]) keys[key_count++] = hash(e->id);
	keys[key_count++] = hash(e->tag);
	if (e->classes) {
		const char* p = e->classes;
		while (*p && key_count < 8) {
			while (is_space(*p)) p++;
			char name[40];
			int n = 0;
			while (*p && !is_space(*p)) { if (n < 39) name[n++] = *p; p++; }
			name[n] = '\0';
			if (n) keys[key_count++] = hash(name);
		}
	}
	for (int i = 0; i < g_rule_count && count < 512; i++) {
		rule_t* r = &g_rules[i];
		int k = 0;
		while (k < key_count && keys[k] != r->key) k++;
		if (k == key_count) continue;
		if (rule_matches(r, e)) matched[count++] = i;
	}
	/* insertion sort by (specificity, order) */
	for (int i = 1; i < count; i++) {
		int v = matched[i], j = i - 1;
		rule_t* rv = &g_rules[v];
		while (j >= 0) {
			rule_t* rj = &g_rules[matched[j]];
			if (rj->specificity < rv->specificity || (rj->specificity == rv->specificity && rj->order < rv->order)) break;
			matched[j + 1] = matched[j];
			j--;
		}
		matched[j + 1] = v;
	}
	for (int i = 0; i < count; i++) {
		const css_style_t* s = &g_rules[matched[i]].style;
		if (s->set & CSS_COLOR) out->color = s->color;
		if (s->set & CSS_BOLD) out->bold = s->bold;
		if (s->set & CSS_SIZE) out->size = s->size;
		if (s->set & CSS_MONO) out->mono = s->mono;
		if (s->set & CSS_HIDDEN) out->hidden = s->hidden;
		if (s->set & CSS_ALIGN) out->align = s->align;
		if (s->set & CSS_PRE) out->pre = s->pre;
		if (s->set & CSS_LIST_NONE) out->list_none = s->list_none;
		if (s->set & CSS_BLOCK) out->block = s->block;
		if (s->set & CSS_UNDERLINE) out->underline = s->underline;
		if (s->set & CSS_FLEX) out->flex = s->flex;
		if (s->set & CSS_FLEX_DIR) out->flex_column = s->flex_column;
		out->set |= s->set;
	}
}
