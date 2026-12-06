// SPDX-License-Identifier: GPL-2.0-only
/*
 * Calculator - a standard calculator built on the RitOS UI toolkit.
 *
 * Keyboard: digits, . + - * / %, Enter or = to calculate, Backspace,
 * Escape clears.
 */
#include <ritos.h>

#define W 336
#define H 516
#define COLS 4
#define ROWS 6
#define GAP 4
#define PAD 10

enum {
	K_NONE, K_DIGIT, K_POINT, K_OP, K_EQUALS, K_CLEAR, K_CLEAR_ENTRY, K_BACK,
	K_PERCENT, K_INVERSE, K_SQUARE, K_ROOT, K_NEGATE
};

typedef struct {
	const char* text;
	int kind;
	char value;                 /* digit or operator */
} calc_key_t;

static const calc_key_t g_keys[ROWS][COLS] = {
	{ { "%", K_PERCENT, 0 }, { "CE", K_CLEAR_ENTRY, 0 }, { "C", K_CLEAR, 0 }, { "⌫", K_BACK, 0 } },
	{ { "1/x", K_INVERSE, 0 }, { "x²", K_SQUARE, 0 }, { "√x", K_ROOT, 0 }, { "÷", K_OP, '/' } },
	{ { "7", K_DIGIT, '7' }, { "8", K_DIGIT, '8' }, { "9", K_DIGIT, '9' }, { "×", K_OP, '*' } },
	{ { "4", K_DIGIT, '4' }, { "5", K_DIGIT, '5' }, { "6", K_DIGIT, '6' }, { "−", K_OP, '-' } },
	{ { "1", K_DIGIT, '1' }, { "2", K_DIGIT, '2' }, { "3", K_DIGIT, '3' }, { "+", K_OP, '+' } },
	{ { "+/−", K_NEGATE, 0 }, { "0", K_DIGIT, '0' }, { ".", K_POINT, 0 }, { "=", K_EQUALS, 0 } },
};

static int  g_win, g_display, g_expression;
static int  g_buttons[ROWS][COLS];

static char   g_entry[32] = "0";   /* number being typed or shown */
static double g_acc = 0;           /* left operand                */
static char   g_op = 0;            /* pending operator            */
static int    g_fresh = 1;         /* next digit starts a number  */
static int    g_error = 0;
static char   g_history[96] = "";

/* ── Numbers ──────────────────────────────────────────────────────────── */

static double parse(const char* s) {
	double v = 0, scale = 0;
	int negative = 0;
	if (*s == '-') { negative = 1; s++; }
	for (; *s; s++) {
		if (*s == '.') { scale = 1; continue; }
		if (*s < '0' || *s > '9') break;
		if (scale > 0) { scale /= 10; v += (*s - '0') * scale; }
		else v = v * 10 + (*s - '0');
	}
	return negative ? -v : v;
}

/* Up to 12 significant digits, no trailing zeros, separators added by
 * the display */
static void format_number(double v, char* out, int size) {
	if (v != v || v > 1e15 || v < -1e15) { rt_copy(out, "Overflow", (size_t)size); g_error = 1; return; }
	int negative = v < 0;
	if (negative) v = -v;
	unsigned long long whole = (unsigned long long)v;
	double frac = v - (double)whole;
	int digits = 0;
	for (unsigned long long t = whole; t; t /= 10) digits++;
	int decimals = 12 - (digits ? digits : 1);
	if (decimals < 0) decimals = 0;
	if (decimals > 10) decimals = 10;
	unsigned long long scale = 1;
	for (int i = 0; i < decimals; i++) scale *= 10;
	unsigned long long f = (unsigned long long)(frac * (double)scale + 0.5);
	if (f >= scale) { whole++; f -= scale; }

	char buf[48];
	int n = 0;
	if (negative && (whole || f)) buf[n++] = '-';
	char w[24];
	int wn = 0;
	do { w[wn++] = (char)('0' + whole % 10); whole /= 10; } while (whole);
	while (wn) buf[n++] = w[--wn];
	if (decimals && f) {
		char d[16];
		for (int i = decimals - 1; i >= 0; i--) { d[i] = (char)('0' + f % 10); f /= 10; }
		int last = decimals - 1;
		while (last >= 0 && d[last] == '0') last--;
		buf[n++] = '.';
		for (int i = 0; i <= last; i++) buf[n++] = d[i];
	}
	buf[n] = '\0';
	rt_copy(out, buf, (size_t)size);
}

/* 1234567.5 -> 1,234,567.5 */
static void group(const char* in, char* out, int size) {
	int n = 0, start = 0;
	if (in[0] == '-') { out[n++] = '-'; start = 1; }
	int int_len = 0;
	while (in[start + int_len] && in[start + int_len] != '.') int_len++;
	for (int i = 0; i < int_len && n < size - 2; i++) {
		if (i && (int_len - i) % 3 == 0) out[n++] = ',';
		out[n++] = in[start + i];
	}
	for (const char* p = in + start + int_len; *p && n < size - 1; p++) out[n++] = *p;
	out[n] = '\0';
}

static const char* op_symbol(char op) {
	switch (op) {
	case '+': return "+";
	case '-': return "−";
	case '*': return "×";
	case '/': return "÷";
	}
	return "";
}

/* ── Display ──────────────────────────────────────────────────────────── */

static void refresh(void) {
	char shown[48];
	if (g_error) rt_copy(shown, g_entry, sizeof(shown));
	else group(g_entry, shown, sizeof(shown));
	/* Long numbers use the smaller heading font */
	int big = gfx_text_width(shown, RITOS_FONT_DISPLAY) <= W - 2 * PAD - 8;
	ui_style(g_win, g_display, (big ? UI_TEXT_DISPLAY : UI_TEXT_TITLE) | UI_ALIGN_RIGHT);
	ui_set_text(g_win, g_display, shown);
	ui_set_text(g_win, g_expression, g_history);
}

static void reset(void) {
	rt_copy(g_entry, "0", sizeof(g_entry));
	g_acc = 0; g_op = 0; g_fresh = 1; g_error = 0;
	g_history[0] = '\0';
}

static double apply(double a, char op, double b) {
	switch (op) {
	case '+': return a + b;
	case '-': return a - b;
	case '*': return a * b;
	case '/':
		if (b == 0) { g_error = 1; return 0; }
		return a / b;
	}
	return b;
}

static void show_result(double v) {
	format_number(v, g_entry, sizeof(g_entry));
	if (g_error && !strcmp(g_entry, "0")) rt_copy(g_entry, "Cannot divide by zero", sizeof(g_entry));
	g_fresh = 1;
}

static void press(int kind, char value) {
	if (g_error && kind != K_DIGIT && kind != K_CLEAR && kind != K_CLEAR_ENTRY) return;
	if (g_error) reset();
	char number[32];
	switch (kind) {
	case K_DIGIT:
		if (g_fresh) { g_entry[0] = '\0'; g_fresh = 0; }
		if (!strcmp(g_entry, "0")) g_entry[0] = '\0';
		if (strlen(g_entry) < 16) {
			size_t n = strlen(g_entry);
			g_entry[n] = value; g_entry[n + 1] = '\0';
		}
		break;
	case K_POINT:
		if (g_fresh) { rt_copy(g_entry, "0", sizeof(g_entry)); g_fresh = 0; }
		if (!strchr(g_entry, '.')) strcat(g_entry, ".");
		break;
	case K_BACK:
		if (g_fresh) break;
		g_entry[strlen(g_entry) - 1] = '\0';
		if (!g_entry[0] || !strcmp(g_entry, "-")) rt_copy(g_entry, "0", sizeof(g_entry));
		break;
	case K_CLEAR_ENTRY:
		rt_copy(g_entry, "0", sizeof(g_entry));
		g_fresh = 1;
		break;
	case K_CLEAR:
		reset();
		break;
	case K_NEGATE:
		if (!strcmp(g_entry, "0")) break;
		if (g_entry[0] == '-') memmove(g_entry, g_entry + 1, strlen(g_entry));
		else { memmove(g_entry + 1, g_entry, strlen(g_entry) + 1); g_entry[0] = '-'; }
		break;
	case K_OP: {
		double v = parse(g_entry);
		if (g_op && !g_fresh) v = apply(g_acc, g_op, v);
		else if (g_op && g_fresh) v = g_acc;     /* changing the operator */
		g_acc = v;
		g_op = value;
		show_result(v);
		format_number(g_acc, number, sizeof(number));
		rt_format(g_history, sizeof(g_history), "%s %s", number, op_symbol(g_op));
		break;
	}
	case K_EQUALS: {
		if (!g_op) break;
		double b = parse(g_entry);
		char left[32], right[32];
		format_number(g_acc, left, sizeof(left));
		format_number(b, right, sizeof(right));
		rt_format(g_history, sizeof(g_history), "%s %s %s =", left, op_symbol(g_op), right);
		double v = apply(g_acc, g_op, b);
		g_op = 0;
		show_result(v);
		break;
	}
	case K_PERCENT: {
		double v = parse(g_entry);
		v = g_op ? g_acc * v / 100 : v / 100;
		show_result(v);
		break;
	}
	case K_INVERSE: {
		double v = parse(g_entry);
		if (v == 0) { g_error = 1; rt_copy(g_entry, "Cannot divide by zero", sizeof(g_entry)); break; }
		show_result(1 / v);
		break;
	}
	case K_SQUARE: {
		double v = parse(g_entry);
		show_result(v * v);
		break;
	}
	case K_ROOT: {
		double v = parse(g_entry);
		if (v < 0) { g_error = 1; rt_copy(g_entry, "Invalid input", sizeof(g_entry)); break; }
		/* Newton's method */
		double r = v > 1 ? v / 2 : 1;
		for (int i = 0; i < 60 && v > 0; i++) r = (r + v / r) / 2;
		show_result(v == 0 ? 0 : r);
		break;
	}
	}
	refresh();
}

static void key(uint32_t k) {
	if (k >= '0' && k <= '9') press(K_DIGIT, (char)k);
	else if (k == '.' || k == ',') press(K_POINT, 0);
	else if (k == '+' || k == '-' || k == '*' || k == '/') press(K_OP, (char)k);
	else if (k == 'x' || k == 'X') press(K_OP, '*');
	else if (k == '=' || k == '\n') press(K_EQUALS, 0);
	else if (k == '%') press(K_PERCENT, 0);
	else if (k == '\b') press(K_BACK, 0);
	else if (k == RITOS_KEY_DELETE) press(K_CLEAR_ENTRY, 0);
	else if (k == RITOS_KEY_ESCAPE) press(K_CLEAR, 0);
}

int main(void) {
	g_win = ui_window("Calculator", W, H, 0);
	if (g_win < 0) return 1;

	g_expression = ui_label(g_win, PAD + 6, 18, W - 2 * PAD - 12, 22, "");
	ui_style(g_win, g_expression, UI_TEXT_BODY | UI_TEXT_SECONDARY | UI_ALIGN_RIGHT);
	g_display = ui_label(g_win, PAD + 6, 44, W - 2 * PAD - 12, 66, "0");

	int top = 124;
	int bw = (W - 2 * PAD - (COLS - 1) * GAP) / COLS;
	int bh = (H - top - PAD - (ROWS - 1) * GAP) / ROWS;
	for (int r = 0; r < ROWS; r++)
		for (int c = 0; c < COLS; c++) {
			const calc_key_t* k = &g_keys[r][c];
			int id = ui_button(g_win, PAD + c * (bw + GAP), top + r * (bh + GAP), bw, bh, k->text);
			g_buttons[r][c] = id;
			if (k->kind == K_EQUALS) {
				ui_style(g_win, id, UI_STYLE_ACCENT | UI_TEXT_SUBTITLE);
			} else if (k->kind == K_DIGIT || k->kind == K_POINT || k->kind == K_NEGATE) {
				ui_style(g_win, id, UI_TEXT_SUBTITLE);
			} else {
				/* functions and operators: the secondary button face */
				ui_style(g_win, id, UI_STYLE_ALT | (k->kind == K_OP ? UI_TEXT_SUBTITLE : UI_TEXT_BODY));
			}
		}
	refresh();

	ritos_event e;
	while (ui_wait(&e, 0)) {
		if (e.type == RITOS_EVENT_CLOSE) break;
		if (e.type == RITOS_EVENT_KEY) key(e.key);
		if (e.type == UI_EVENT_CLICK)
			for (int r = 0; r < ROWS; r++)
				for (int c = 0; c < COLS; c++)
					if (g_buttons[r][c] == e.x) press(g_keys[r][c].kind, g_keys[r][c].value);
	}
	return 0;
}
