// SPDX-License-Identifier: GPL-2.0-only
/*
 * The small C library of the RitOS SDK: memory and text helpers and
 * rt_format. Everything here runs inside the program and needs nothing
 * else (system modules link it without the rest of the runtime).
 */
#include <ritos.h>
#include <stdarg.h>

void* memset(void* dst, int value, size_t n) {
	uint8_t* d = (uint8_t*)dst;
	uint32_t v = (uint8_t)value * 0x01010101u;
	while (n && ((uint32_t)d & 3)) { *d++ = (uint8_t)value; n--; }
	while (n >= 4) { *(uint32_t*)d = v; d += 4; n -= 4; }
	while (n--) *d++ = (uint8_t)value;
	return dst;
}

void* memcpy(void* dst, const void* src, size_t n) {
	uint8_t* d = (uint8_t*)dst;
	const uint8_t* s = (const uint8_t*)src;
	if ((((uint32_t)d | (uint32_t)s) & 3) == 0) {
		while (n >= 4) { *(uint32_t*)d = *(const uint32_t*)s; d += 4; s += 4; n -= 4; }
	}
	while (n--) *d++ = *s++;
	return dst;
}

void* memmove(void* dst, const void* src, size_t n) {
	uint8_t* d = (uint8_t*)dst;
	const uint8_t* s = (const uint8_t*)src;
	if (d == s || n == 0) return dst;
	if (d < s || d >= s + n) return memcpy(dst, src, n);
	while (n--) d[n] = s[n];
	return dst;
}

int memcmp(const void* a, const void* b, size_t n) {
	const uint8_t* x = (const uint8_t*)a;
	const uint8_t* y = (const uint8_t*)b;
	for (size_t i = 0; i < n; i++)
		if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
	return 0;
}

size_t strlen(const char* s) {
	size_t n = 0;
	while (s[n]) n++;
	return n;
}

int strcmp(const char* a, const char* b) {
	while (*a && *a == *b) { a++; b++; }
	return (uint8_t)*a - (uint8_t)*b;
}

int strncmp(const char* a, const char* b, size_t n) {
	for (size_t i = 0; i < n; i++) {
		if (a[i] != b[i] || !a[i]) return (uint8_t)a[i] - (uint8_t)b[i];
	}
	return 0;
}

char* strcpy(char* dst, const char* src) {
	char* d = dst;
	while ((*d++ = *src++)) {}
	return dst;
}

char* strncpy(char* dst, const char* src, size_t n) {
	size_t i = 0;
	for (; i < n && src[i]; i++) dst[i] = src[i];
	for (; i < n; i++) dst[i] = '\0';
	return dst;
}

char* strcat(char* dst, const char* src) {
	strcpy(dst + strlen(dst), src);
	return dst;
}

char* strchr(const char* s, int c) {
	for (;; s++) {
		if (*s == (char)c) return (char*)s;
		if (!*s) return 0;
	}
}

char* strrchr(const char* s, int c) {
	const char* found = 0;
	for (;; s++) {
		if (*s == (char)c) found = s;
		if (!*s) return (char*)found;
	}
}

char* strstr(const char* haystack, const char* needle) {
	size_t n = strlen(needle);
	if (!n) return (char*)haystack;
	for (; *haystack; haystack++)
		if (*haystack == *needle && strncmp(haystack, needle, n) == 0) return (char*)haystack;
	return 0;
}

size_t rt_copy(char* dst, const char* src, size_t size) {
	size_t n = strlen(src);
	if (size) {
		size_t c = n < size - 1 ? n : size - 1;
		memcpy(dst, src, c);
		dst[c] = '\0';
	}
	return n;
}

int rt_atoi(const char* s) {
	int sign = 1, v = 0;
	while (*s == ' ' || *s == '\t') s++;
	if (*s == '-') { sign = -1; s++; }
	else if (*s == '+') s++;
	while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
	return sign * v;
}

/* ── rt_format ────────────────────────────────────────────────────────── */

typedef struct {
	char* out;
	int   size;
	int   len;
} sink_t;

static void put(sink_t* s, char c) {
	if (s->len < s->size - 1) s->out[s->len] = c;
	s->len++;
}

static void put_padded(sink_t* s, const char* text, int n, int width, int left, char pad) {
	if (!left) for (int i = n; i < width; i++) put(s, pad);
	for (int i = 0; i < n; i++) put(s, text[i]);
	if (left) for (int i = n; i < width; i++) put(s, ' ');
}

static int unsigned_text(char* buf, uint32_t v, int base, int upper) {
	const char* digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
	char tmp[16];
	int n = 0;
	do { tmp[n++] = digits[v % (uint32_t)base]; v /= (uint32_t)base; } while (v);
	for (int i = 0; i < n; i++) buf[i] = tmp[n - 1 - i];
	return n;
}

int rt_format(char* out, int size, const char* f, ...) {
	sink_t s = { out, size > 0 ? size : 1, 0 };
	va_list ap;
	va_start(ap, f);
	for (; *f; f++) {
		if (*f != '%') { put(&s, *f); continue; }
		f++;
		int left = 0, width = 0, precision = -1;
		char pad = ' ';
		while (*f == '-' || *f == '0') {
			if (*f == '-') left = 1; else pad = '0';
			f++;
		}
		while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
		if (*f == '.') {
			f++;
			precision = 0;
			while (*f >= '0' && *f <= '9') precision = precision * 10 + (*f++ - '0');
		}
		if (*f == 'l') f++;
		char buf[40];
		int n = 0;
		switch (*f) {
		case 'd': case 'i': {
			int v = va_arg(ap, int);
			uint32_t u = v < 0 ? (uint32_t)(-(v + 1)) + 1u : (uint32_t)v;
			if (v < 0) buf[n++] = '-';
			n += unsigned_text(buf + n, u, 10, 0);
			if (v < 0 && pad == '0' && !left) {
				put(&s, '-');
				put_padded(&s, buf + 1, n - 1, width - 1, 0, '0');
				n = -1;
			}
			break;
		}
		case 'u': n = unsigned_text(buf, va_arg(ap, uint32_t), 10, 0); break;
		case 'x': n = unsigned_text(buf, va_arg(ap, uint32_t), 16, 0); break;
		case 'X': n = unsigned_text(buf, va_arg(ap, uint32_t), 16, 1); break;
		case 'p':
			buf[0] = '0'; buf[1] = 'x';
			n = 2 + unsigned_text(buf + 2, (uint32_t)va_arg(ap, void*), 16, 0);
			break;
		case 'c': buf[0] = (char)va_arg(ap, int); n = 1; break;
		case 'f': {
			double v = va_arg(ap, double);
			if (precision < 0) precision = 2;
			if (precision > 6) precision = 6;
			if (v < 0) { buf[n++] = '-'; v = -v; }
			uint32_t scale = 1;
			for (int i = 0; i < precision; i++) scale *= 10;
			double r = v * scale + 0.5;
			if (r > 4000000000.0) r = 4000000000.0;
			uint32_t whole = (uint32_t)r;
			n += unsigned_text(buf + n, whole / scale, 10, 0);
			if (precision) {
				buf[n++] = '.';
				char frac[16];
				int fn = unsigned_text(frac, whole % scale, 10, 0);
				for (int i = fn; i < precision; i++) buf[n++] = '0';
				for (int i = 0; i < fn; i++) buf[n++] = frac[i];
			}
			break;
		}
		case 's': {
			const char* t = va_arg(ap, const char*);
			if (!t) t = "(null)";
			int len = (int)strlen(t);
			if (precision >= 0 && len > precision) len = precision;
			put_padded(&s, t, len, width, left, ' ');
			n = -1;
			break;
		}
		case '%': buf[0] = '%'; n = 1; break;
		case '\0': f--; n = 0; break;
		default: buf[0] = '%'; buf[1] = *f; n = 2; break;
		}
		if (n >= 0) put_padded(&s, buf, n, width, left, left ? ' ' : pad);
	}
	va_end(ap);
	if (s.size > 0) s.out[s.len < s.size - 1 ? s.len : s.size - 1] = '\0';
	return s.len;
}
