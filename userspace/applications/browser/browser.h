/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BROWSER_H
#define BROWSER_H

/*
 * Browser - the RitOS web browser. The parts:
 *   main.c    window, navigation, history, events, drawing
 *   net.c     HTTP and HTTPS (BearSSL), cookies, redirects
 *   css.c     style sheets: parsing and matching rules to elements
 *   layout.c  HTML to positioned text, images and form fields
 *   images.c  PNG, JPEG, GIF and BMP pictures (stb_image)
 */

#include <ritos.h>

#define URL_MAX   1024
#define PAGE_MAX  (6 * 1024 * 1024)

/* ── Text helpers (main.c) ─────────────────────────────────────────────── */

typedef struct { char* data; int length, size; } buffer_t;

int   buffer_add(buffer_t* b, const char* data, int n);
void  buffer_free(buffer_t* b);
char  lower(char c);
int   is_space(char c);
int   starts_with_i(const char* s, const char* prefix);
int   same_i(const char* a, const char* b);
int   ends_with_i(const char* s, const char* end);
char* find_i(const char* hay, const char* needle);
void  url_encode(const char* s, char* out, int max);
void  resolve_url(const char* base, const char* href, char* out, int max);

/* Keep the window alive during long work. Clicks and keys that arrive are
 * kept for the main loop; returns 1 when the user asked to stop. */
int   pump(void);
void  set_status(const char* text);

/* ── Network (net.c) ──────────────────────────────────────────────────── */

typedef struct {
	int      status;
	char     type[96];
	char     location[URL_MAX];
	char     url[URL_MAX];       /* where the answer came from (after redirects) */
	buffer_t body;
} response_t;

/* GET (body 0) or POST a URL, following redirects. quiet: no status line
 * updates (pictures, style sheets). 1 when an answer came. */
int  http_fetch(const char* url, const char* post_body, response_t* r, char* error,
                int error_max, int quiet, int max_bytes);
void response_free(response_t* r);

/* ── Style sheets (css.c) ─────────────────────────────────────────────── */

#define CSS_SIZE_SMALL 0
#define CSS_SIZE_BODY  1

typedef struct {
	/* each value applies only when its flag is set */
	uint32_t set;
	uint32_t color;
	int      bold;
	int      size;           /* 0 small, 1 body, 2 subtitle, 3 h2, 4 h1 */
	int      mono;
	int      hidden;
	int      align;          /* 0 left, 1 centre, 2 right */
	int      pre;
	int      list_none;
	int      block;
	int      underline;
	int      flex;           /* display: flex / inline-flex */
	int      flex_column;    /* flex-direction: column */
} css_style_t;

#define CSS_COLOR     0x001
#define CSS_BOLD      0x002
#define CSS_SIZE      0x004
#define CSS_MONO      0x008
#define CSS_HIDDEN    0x010
#define CSS_ALIGN     0x020
#define CSS_PRE       0x040
#define CSS_LIST_NONE 0x080
#define CSS_BLOCK     0x100
#define CSS_UNDERLINE 0x200
#define CSS_FLEX      0x400
#define CSS_FLEX_DIR  0x800

/* What CSS needs to know about an element and its ancestors */
typedef struct css_element {
	const char* tag;
	const char* id;
	const char* classes;     /* space separated */
	const struct css_element* parent;
} css_element_t;

void css_reset(void);
void css_add_sheet(const char* text, int length);
int  css_rule_count(void);
/* Apply the rules that match, in cascade order, onto *out */
void css_apply(const css_element_t* e, css_style_t* out);
/* Declarations from a style="..." attribute */
void css_apply_inline(const char* text, css_style_t* out);
int  css_parse_color(const char* text, uint32_t* out);

/* ── Pictures (images.c) ──────────────────────────────────────────────── */

typedef struct {
	char      url[URL_MAX];
	int       state;         /* 0 waiting, 1 ready, 2 failed */
	int       w, h;          /* pixels kept (scaled down if large) */
	uint32_t* argb;
} image_t;

image_t* image_find(const char* url);
image_t* image_want(const char* url);         /* adds it to the queue */
image_t* image_next_waiting(void);
/* Decode data into img (scaled to fit max_w); 1 on success */
int      image_decode(image_t* img, const unsigned char* data, int length, int max_w);
void     image_forget_all(void);
int      image_waiting_count(void);

#endif

/* ── Layout (layout.c) ────────────────────────────────────────────────── */

enum { ITEM_TEXT, ITEM_RULE, ITEM_BULLET, ITEM_IMAGE, ITEM_FIELD, ITEM_BUTTON, ITEM_BOX };

typedef struct {
	int      x, y, w, h;
	int      text;           /* offset in the text pool, -1 none */
	int      link;           /* index in the link list, -1 none */
	int      field;          /* form field, -1 none */
	uint32_t color;
	image_t* image;
	uint8_t  kind, font, underline;
} item_t;

enum { FIELD_TEXT, FIELD_PASSWORD, FIELD_HIDDEN, FIELD_CHECKBOX, FIELD_RADIO,
       FIELD_SUBMIT, FIELD_SELECT, FIELD_TEXTAREA };

typedef struct {
	int  form;
	int  type;
	int  checked;
	int  changed;            /* edited by the user: kept across layouts */
	char name[64];
	char value[512];
	char label[64];          /* buttons, selects */
} field_t;

typedef struct {
	char action[URL_MAX];
	int  post;
} form_t;

extern item_t*  g_items;
extern int      g_item_count;
extern int      g_page_height;
extern char     g_title[160];
extern char     g_base[URL_MAX];
extern char     g_refresh[URL_MAX];
extern int      g_refresh_seconds;
extern field_t* g_fields;
extern int      g_field_count;
extern form_t*  g_forms;
extern int      g_form_count;
extern uint32_t g_page_colour;

const char* item_text(const item_t* it);
const char* link_url(int link);

/* Before the first layout of a page: title, base, refresh, style sheets
 * (linked ones are downloaded) */
void page_prepare(const char* html, int length, const char* url);
/* A new page: forget fields and forms */
void page_forget(void);
void layout_page(const char* source, int length, int is_html, int width, int dark);
