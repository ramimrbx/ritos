// SPDX-License-Identifier: GPL-2.0-only
/*
 * HTTP and HTTPS for the Browser.
 *
 * Connections are TCP through the RitOS network API. For https the bytes go
 * through BearSSL (TLS 1.0 to 1.2), which checks the server's certificate
 * chain against the root certificates in trust_anchors.c and the name of
 * the site. Cookies are kept for the session.
 */
#include "browser.h"
#include <bearssl.h>

extern const br_x509_trust_anchor ritos_trust_anchors[];
extern const size_t ritos_trust_anchor_count;

/* ── Connections ──────────────────────────────────────────────────────── */

typedef struct {
	int handle;
	int secure;
	int stopped;
	uint32_t deadline_ms;
	br_ssl_client_context  sc;
	br_x509_minimal_context xc;
	br_sslio_context io;
	unsigned char buffer[BR_SSL_BUFSIZE_BIDI];
} connection_t;

static int socket_read(void* context, unsigned char* data, size_t length) {
	connection_t* c = (connection_t*)context;
	uint32_t start = rt_uptime_ms();
	for (;;) {
		int n = rt_receive(c->handle, data, (int)length, 50);
		if (n > 0) return n;
		if (n != RITOS_NET_TIMEOUT) return -1;
		if (pump()) { c->stopped = 1; return -1; }
		if (rt_uptime_ms() - start > 25000) return -1;
	}
}

static int socket_write(void* context, const unsigned char* data, size_t length) {
	connection_t* c = (connection_t*)context;
	int n = rt_send(c->handle, data, (int)length);
	return n > 0 ? n : -1;
}

static uint32_t rdtsc_low(void) {
	uint32_t low, high;
	__asm__ volatile("rdtsc" : "=a"(low), "=d"(high));
	return low ^ high;
}

/* Days from 1 January of year 0 (proleptic Gregorian), as BearSSL counts */
static uint32_t days_since_year_zero(int y, int m, int d) {
	static const int before[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
	uint32_t days = (uint32_t)y * 365 + (uint32_t)((y + 3) / 4 - (y + 99) / 100 + (y + 399) / 400);
	days += (uint32_t)before[(m - 1) % 12] + (uint32_t)(d - 1);
	int leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
	if (leap && m > 2) days++;
	return days;
}

static const char* tls_problem(int code) {
	if (code == BR_ERR_X509_EXPIRED) return "The site's certificate has expired, or this computer's clock is wrong.";
	if (code == BR_ERR_X509_BAD_SERVER_NAME) return "The site's certificate is for a different name.";
	if (code == BR_ERR_X509_NOT_TRUSTED) return "The site's certificate is not signed by a trusted authority.";
	if (code >= BR_ERR_X509_OK && code < BR_ERR_X509_OK + 64) return "The site's certificate could not be verified.";
	if (code == BR_ERR_BAD_VERSION || code == BR_ERR_BAD_CIPHER_SUITE || code == BR_ERR_UNSUPPORTED_VERSION)
		return "The site needs a newer TLS version than the browser has (TLS 1.3 only).";
	return "The secure connection failed.";
}

static int connect_to(connection_t* c, const char* host, int port, int secure, int quiet,
                      char* error, int error_max) {
	char text[300];
	memset(c, 0, sizeof(*c) - sizeof(c->buffer));
	c->secure = secure;
	if (!quiet) { rt_format(text, sizeof(text), "Looking up %s...", host); set_status(text); }
	if (pump()) { rt_copy(error, "Loading was stopped.", (size_t)error_max); return 0; }
	uint32_t ip;
	if (rt_resolve(host, &ip) != 0) {
		rt_format(error, error_max, "The server %s could not be found. Check the address and the network.", host);
		return 0;
	}
	if (!quiet) { rt_format(text, sizeof(text), "Connecting to %s...", host); set_status(text); }
	c->handle = rt_connect(ip, port, 10000);
	if (c->handle <= 0) { rt_format(error, error_max, "%s did not answer.", host); return 0; }
	if (!secure) return 1;

	if (!quiet) { rt_format(text, sizeof(text), "Securing the connection to %s...", host); set_status(text); }
	br_ssl_client_init_full(&c->sc, &c->xc, ritos_trust_anchors, ritos_trust_anchor_count);
	br_ssl_engine_set_buffer(&c->sc.eng, c->buffer, sizeof(c->buffer), 1);
	/* Randomness: time-stamp counter jitter (the system seeder adds RDRAND
	 * where the processor has it) */
	unsigned char seed[64];
	for (int i = 0; i < 64; i++) {
		uint32_t t = rdtsc_low();
		for (volatile int k = 0; k < (int)(t & 63); k++) { }
		seed[i] = (unsigned char)(t ^ (t >> 8) ^ (t >> 16) ^ rdtsc_low());
	}
	br_ssl_engine_inject_entropy(&c->sc.eng, seed, sizeof(seed));
	int y, mo, d, h, mi, s;
	rt_date(&y, &mo, &d);
	rt_time(&h, &mi, &s);
	br_x509_minimal_set_time(&c->xc, days_since_year_zero(y, mo, d), (uint32_t)(h * 3600 + mi * 60 + s));
	if (!br_ssl_client_reset(&c->sc, host, 0)) {
		rt_copy(error, "The secure connection could not be set up.", (size_t)error_max);
		rt_close(c->handle);
		return 0;
	}
	br_sslio_init(&c->io, &c->sc.eng, socket_read, c, socket_write, c);
	return 1;
}

static int connection_write(connection_t* c, const void* data, int length) {
	if (!c->secure) return rt_send(c->handle, data, length) == length;
	if (br_sslio_write_all(&c->io, data, (size_t)length) < 0) return 0;
	return br_sslio_flush(&c->io) == 0;
}

/* > 0 bytes, 0 finished, -1 error, -2 nothing yet */
static int connection_read(connection_t* c, void* out, int max) {
	if (!c->secure) return rt_receive(c->handle, out, max, 50);
	int n = br_sslio_read(&c->io, out, (size_t)max);
	if (n > 0) return n;
	int code = br_ssl_engine_last_error(&c->sc.eng);
	if (code == BR_ERR_OK || code == BR_ERR_IO) return 0;   /* closed (with or without notice) */
	return -1;
}

static void connection_close(connection_t* c) {
	if (c->handle > 0) rt_close(c->handle);
	c->handle = 0;
}

/* ── Cookies ──────────────────────────────────────────────────────────── */

#define COOKIES 96

typedef struct { char domain[64]; char name[64]; char value[256]; } cookie_t;

static cookie_t g_cookies[COOKIES];
static int g_cookie_next;

static int domain_matches(const char* host, const char* domain) {
	if (same_i(host, domain)) return 1;
	size_t h = strlen(host), d = strlen(domain);
	return h > d && host[h - d - 1] == '.' && same_i(host + h - d, domain);
}

static void cookie_store(const char* host, const char* line) {
	char name[64], value[256], domain[64];
	int n = 0;
	while (*line == ' ') line++;
	while (*line && *line != '=' && *line != ';' && n < 63) name[n++] = *line++;
	name[n] = '\0';
	if (*line != '=' || !n) return;
	line++;
	n = 0;
	while (*line && *line != ';' && n < 255) value[n++] = *line++;
	value[n] = '\0';
	rt_copy(domain, host, sizeof(domain));
	const char* d = find_i(line, "domain=");
	if (d) {
		d += 7;
		if (*d == '.') d++;
		n = 0;
		while (d[n] && d[n] != ';' && d[n] != ' ' && n < 63) { domain[n] = d[n]; n++; }
		domain[n] = '\0';
		if (!domain_matches(host, domain)) rt_copy(domain, host, sizeof(domain));
	}
	int expired = find_i(line, "max-age=0") != 0 || find_i(line, "max-age=-") != 0;
	for (int i = 0; i < COOKIES; i++) {
		if (g_cookies[i].name[0] && same_i(g_cookies[i].domain, domain) && !strcmp(g_cookies[i].name, name)) {
			if (expired) g_cookies[i].name[0] = '\0';
			else rt_copy(g_cookies[i].value, value, sizeof(value));
			return;
		}
	}
	if (expired) return;
	cookie_t* c = &g_cookies[g_cookie_next];
	g_cookie_next = (g_cookie_next + 1) % COOKIES;
	rt_copy(c->domain, domain, sizeof(c->domain));
	rt_copy(c->name, name, sizeof(c->name));
	rt_copy(c->value, value, sizeof(c->value));
}

static void cookie_header(const char* host, buffer_t* out) {
	int first = 1;
	for (int i = 0; i < COOKIES; i++) {
		cookie_t* c = &g_cookies[i];
		if (!c->name[0] || !domain_matches(host, c->domain)) continue;
		buffer_add(out, first ? "Cookie: " : "; ", first ? 8 : 2);
		buffer_add(out, c->name, (int)strlen(c->name));
		buffer_add(out, "=", 1);
		buffer_add(out, c->value, (int)strlen(c->value));
		first = 0;
	}
	if (!first) buffer_add(out, "\r\n", 2);
}

/* ── HTTP ─────────────────────────────────────────────────────────────── */

static int parse_url(const char* url, int* secure, char* host, int host_max, int* port,
                     char* path, int path_max) {
	*secure = starts_with_i(url, "https://");
	const char* p = url + (*secure ? 8 : 7);
	int h = 0;
	while (*p && *p != '/' && *p != ':' && *p != '?' && *p != '#' && h < host_max - 1) host[h++] = *p++;
	host[h] = '\0';
	*port = *secure ? 443 : 80;
	if (*p == ':') { p++; *port = rt_atoi(p); while (*p >= '0' && *p <= '9') p++; }
	if (*p == '/') rt_copy(path, p, (size_t)path_max);
	else if (*p == '?') rt_format(path, path_max, "/%s", p);
	else rt_copy(path, "/", (size_t)path_max);
	char* hash = strchr(path, '#');
	if (hash) *hash = '\0';
	return h > 0 && *port > 0 && *port < 65536;
}

/* All values of one header ("\nName:") are given to each() */
static void each_header(const char* headers, const char* name, void (*each)(const char*, void*), void* user) {
	char key[64];
	rt_format(key, sizeof(key), "\n%s:", name);
	const char* at = headers;
	while ((at = find_i(at, key)) != 0) {
		at += strlen(key);
		while (*at == ' ' || *at == '\t') at++;
		char value[1024];
		int n = 0;
		while (at[n] && at[n] != '\r' && at[n] != '\n' && n < (int)sizeof(value) - 1) { value[n] = at[n]; n++; }
		value[n] = '\0';
		each(value, user);
	}
}

typedef struct { char* out; int max; } copy_t;

static void copy_value(const char* value, void* user) {
	copy_t* c = (copy_t*)user;
	rt_copy(c->out, value, (size_t)c->max);
}

static int header_value(const char* headers, const char* name, char* out, int max) {
	out[0] = '\0';
	copy_t c = { out, max };
	each_header(headers, name, copy_value, &c);
	return out[0] != '\0';
}

static void store_cookie(const char* value, void* user) { cookie_store((const char*)user, value); }

static void dechunk(buffer_t* body) {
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
		if (!digits || size <= 0) break;
		if (i + size > body->length) size = body->length - i;
		if (size > 0) buffer_add(&out, body->data + i, size);
		i += size;
		if (i < body->length && body->data[i] == '\r') i++;
		if (i < body->length && body->data[i] == '\n') i++;
	}
	buffer_free(body);
	*body = out;
}

static int request_once(const char* url, const char* post_body, response_t* r, char* error,
                        int error_max, int quiet, int max_bytes) {
	char host[256], path[URL_MAX], text[400];
	int port, secure;
	if (!parse_url(url, &secure, host, sizeof(host), &port, path, sizeof(path))) {
		rt_copy(error, "This address is not valid.", (size_t)error_max);
		return 0;
	}
	connection_t* c = (connection_t*)malloc(sizeof(connection_t));
	if (!c) { rt_copy(error, "Not enough memory.", (size_t)error_max); return 0; }
	if (!connect_to(c, host, port, secure, quiet, error, error_max)) { free(c); return 0; }

	buffer_t request = { 0 };
	char line[URL_MAX + 400];
	char host_header[300];
	if ((secure && port != 443) || (!secure && port != 80)) rt_format(host_header, sizeof(host_header), "%s:%d", host, port);
	else rt_copy(host_header, host, sizeof(host_header));
	int n = rt_format(line, sizeof(line),
	                  "%s %s HTTP/1.1\r\nHost: %s\r\n"
	                  "User-Agent: Mozilla/5.0 (X11; RitOS i686) RitOS-Browser/2.0\r\n"
	                  "Accept: text/html,application/xhtml+xml,text/plain;q=0.9,image/png,image/jpeg,image/gif,*/*;q=0.5\r\n"
	                  "Accept-Encoding: identity\r\nAccept-Language: en-US,en;q=0.9,bn;q=0.8\r\n"
	                  "Connection: close\r\n",
	                  post_body ? "POST" : "GET", path, host_header);
	buffer_add(&request, line, n);
	cookie_header(host, &request);
	if (post_body) {
		n = rt_format(line, sizeof(line), "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: %d\r\n",
		              (int)strlen(post_body));
		buffer_add(&request, line, n);
	}
	buffer_add(&request, "\r\n", 2);
	if (post_body) buffer_add(&request, post_body, (int)strlen(post_body));
	int sent = connection_write(c, request.data, request.length);
	buffer_free(&request);
	if (!sent) {
		int code = secure ? br_ssl_engine_last_error(&c->sc.eng) : 0;
		rt_copy(error, c->stopped ? "Loading was stopped." : secure && code ? tls_problem(code)
		        : "The connection broke while sending the request.", (size_t)error_max);
		connection_close(c);
		free(c);
		return 0;
	}
	if (!quiet) { rt_format(text, sizeof(text), "Waiting for %s...", host); set_status(text); }

	buffer_t all = { 0 };
	char* chunk = (char*)malloc(16384);
	int header_end = -1, content_length = -1, failed = 0;
	uint32_t last_data = rt_uptime_ms();
	while (chunk) {
		int got = connection_read(c, chunk, 16384);
		if (got > 0) {
			if (!buffer_add(&all, chunk, got)) break;
			if (all.length > max_bytes) break;
			last_data = rt_uptime_ms();
			if (header_end < 0) {
				char* end = strstr(all.data, "\r\n\r\n");
				if (end) {
					header_end = (int)(end - all.data) + 4;
					char value[32];
					char saved = all.data[header_end - 2];
					all.data[header_end - 2] = '\0';
					if (header_value(all.data, "Content-Length", value, sizeof(value))) content_length = rt_atoi(value);
					all.data[header_end - 2] = saved;
				}
			}
			if (header_end >= 0) {
				if (!quiet) {
					rt_format(text, sizeof(text), "Loading %s... %d KB", host, (all.length - header_end) / 1024);
					set_status(text);
				}
				if (content_length >= 0 && all.length - header_end >= content_length) break;
			}
		} else if (got == -2) {
			if (rt_uptime_ms() - last_data > 25000) break;
		} else {
			if (got < 0 && header_end < 0) failed = 1;
			break;
		}
		if (pump()) { c->stopped = 1; break; }
	}
	free(chunk);
	int tls_code = secure ? br_ssl_engine_last_error(&c->sc.eng) : 0;
	int stopped = c->stopped;
	connection_close(c);
	free(c);
	if (header_end < 0) {
		buffer_free(&all);
		if (stopped) rt_copy(error, "Loading was stopped.", (size_t)error_max);
		else if (secure && tls_code && tls_code != BR_ERR_IO) rt_copy(error, tls_problem(tls_code), (size_t)error_max);
		else rt_copy(error, failed ? "The connection broke." : "The server sent no answer.", (size_t)error_max);
		return 0;
	}
	all.data[header_end - 2] = '\0';
	const char* status = strchr(all.data, ' ');
	r->status = status ? rt_atoi(status + 1) : 0;
	header_value(all.data, "Content-Type", r->type, sizeof(r->type));
	header_value(all.data, "Location", r->location, sizeof(r->location));
	each_header(all.data, "Set-Cookie", store_cookie, host);
	char encoding[40];
	header_value(all.data, "Transfer-Encoding", encoding, sizeof(encoding));
	buffer_add(&r->body, all.data + header_end, all.length - header_end);
	if (!r->body.data) buffer_add(&r->body, "", 0);
	buffer_free(&all);
	if (find_i(encoding, "chunked")) dechunk(&r->body);
	return 1;
}

int http_fetch(const char* url, const char* post_body, response_t* r, char* error,
               int error_max, int quiet, int max_bytes) {
	char current[URL_MAX];
	rt_copy(current, url, sizeof(current));
	memset(r, 0, sizeof(*r));
	const char* body = post_body;
	for (int hop = 0; hop < 8; hop++) {
		response_t one;
		memset(&one, 0, sizeof(one));
		if (!request_once(current, body, &one, error, error_max, quiet, max_bytes)) return 0;
		if (one.status >= 300 && one.status < 400 && one.location[0]) {
			char next[URL_MAX];
			resolve_url(current, one.location, next, sizeof(next));
			response_free(&one);
			rt_copy(current, next, sizeof(current));
			if (!starts_with_i(current, "http://") && !starts_with_i(current, "https://")) {
				rt_copy(error, "The site sent the browser to an address it cannot open.", (size_t)error_max);
				return 0;
			}
			if (one.status != 307 && one.status != 308) body = 0;   /* POST becomes GET */
			continue;
		}
		*r = one;
		rt_copy(r->url, current, sizeof(r->url));
		return 1;
	}
	rt_copy(error, "The site redirected too many times.", (size_t)error_max);
	return 0;
}

void response_free(response_t* r) {
	buffer_free(&r->body);
}
