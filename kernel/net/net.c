// SPDX-License-Identifier: GPL-2.0-only
/*
 * The RitOS network stack: Ethernet, ARP, IPv4, ICMP, UDP, DHCP, DNS and
 * TCP over one network card.
 *
 * Everything runs in the "network" kernel thread, which polls the card,
 * answers ARP and ping, keeps the DHCP lease and drives TCP timers.
 * Program calls (net_connect, net_receive, ...) reach the same state from
 * their own threads; on this single-processor kernel a section with
 * interrupts off cannot be interrupted, so the stack's tables are only
 * touched inside such sections.
 *
 * TCP keeps it simple and correct rather than fast: segments are accepted
 * in order only (the sender repeats the rest), lost data is sent again
 * from the oldest unacknowledged byte, and every segment is acknowledged
 * at once.
 */
#include <kernel/net.h>
#include <kernel/memory.h>
#include <kernel/string.h>
#include <kernel/debug_log.h>
#include <kernel/interrupts.h>
#include <kernel/scheduler.h>

/* ── Byte order ───────────────────────────────────────────────────────── */

static inline uint16_t htons(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }
static inline uint16_t ntohs(uint16_t v) { return htons(v); }
static inline uint32_t htonl(uint32_t v) {
	return (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24);
}
static inline uint32_t ntohl(uint32_t v) { return htonl(v); }

static uint16_t rd16(const uint8_t* p) { return (uint16_t)((p[0] << 8) | p[1]); }
static uint32_t rd32(const uint8_t* p) {
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static void wr16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void wr32(uint8_t* p, uint32_t v) {
	p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
/* IPv4 addresses stay in network order: the bytes as they are on the wire */
static uint32_t rd_ip(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }
static void wr_ip(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }

static uint32_t sum_words(const uint8_t* p, int length, uint32_t sum) {
	for (int i = 0; i + 1 < length; i += 2) sum += (uint32_t)((p[i] << 8) | p[i + 1]);
	if (length & 1) sum += (uint32_t)(p[length - 1] << 8);
	return sum;
}

static uint16_t fold(uint32_t sum) {
	while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
	return (uint16_t)~sum;
}

/* ── State ────────────────────────────────────────────────────────────── */

#define ETH_ARP  0x0806
#define ETH_IPV4 0x0800
#define PROTO_ICMP 1
#define PROTO_TCP  6
#define PROTO_UDP  17

#define BROADCAST 0xFFFFFFFFu

static net_device_t* g_dev;
static uint32_t g_ip, g_mask, g_gateway, g_dns;
static uint32_t g_sent, g_received;
static uint16_t g_ip_id = 1;
static uint8_t  g_tx[1600];
static uint8_t  g_rx[2048];

void net_register(net_device_t* dev) {
	if (!g_dev) g_dev = dev;
}

/* ── Ethernet ─────────────────────────────────────────────────────────── */

static void eth_send(const uint8_t* dest, uint16_t type, int payload_length) {
	memcpy(g_tx, dest, 6);
	memcpy(g_tx + 6, g_dev->mac, 6);
	wr16(g_tx + 12, type);
	if (g_dev->send(g_dev, g_tx, 14 + payload_length)) g_sent++;
}

/* ── ARP ──────────────────────────────────────────────────────────────── */

#define ARP_ENTRIES 16

typedef struct {
	uint32_t ip;
	uint8_t  mac[6];
	uint8_t  valid;
	uint32_t asked;          /* when we last asked for it (ms) */
	/* one IPv4 packet waiting for this address */
	uint8_t* waiting;
	int      waiting_length;
} arp_entry_t;

static arp_entry_t g_arp[ARP_ENTRIES];
static const uint8_t k_broadcast_mac[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

static arp_entry_t* arp_entry(uint32_t ip, int create) {
	arp_entry_t* free_slot = 0;
	for (int i = 0; i < ARP_ENTRIES; i++) {
		if (g_arp[i].ip == ip && (g_arp[i].valid || g_arp[i].asked)) return &g_arp[i];
		if (!free_slot && !g_arp[i].valid && !g_arp[i].asked) free_slot = &g_arp[i];
	}
	if (!create) return 0;
	if (!free_slot) free_slot = &g_arp[(ip >> 24) % ARP_ENTRIES];
	if (free_slot->waiting) kfree(free_slot->waiting);
	memset(free_slot, 0, sizeof(*free_slot));
	free_slot->ip = ip;
	return free_slot;
}

static void arp_send(uint16_t op, const uint8_t* target_mac, uint32_t target_ip,
                     const uint8_t* dest_mac) {
	uint8_t* a = g_tx + 14;
	wr16(a, 1); wr16(a + 2, ETH_IPV4);
	a[4] = 6; a[5] = 4;
	wr16(a + 6, op);
	memcpy(a + 8, g_dev->mac, 6);
	wr_ip(a + 14, g_ip);
	memcpy(a + 18, target_mac, 6);
	wr_ip(a + 24, target_ip);
	eth_send(dest_mac, ETH_ARP, 28);
}

static void arp_learn(uint32_t ip, const uint8_t* mac) {
	arp_entry_t* e = arp_entry(ip, 1);
	memcpy(e->mac, mac, 6);
	e->valid = 1;
	if (e->waiting) {
		/* Send the packet that was waiting for this address */
		memcpy(g_tx + 14, e->waiting, (size_t)e->waiting_length);
		eth_send(e->mac, ETH_IPV4, e->waiting_length);
		kfree(e->waiting);
		e->waiting = 0;
	}
}

static void arp_input(const uint8_t* a, int length) {
	if (length < 28 || rd16(a) != 1 || rd16(a + 2) != ETH_IPV4) return;
	uint16_t op = rd16(a + 6);
	uint32_t sender_ip = rd_ip(a + 14), target_ip = rd_ip(a + 24);
	uint8_t sender_mac[6];
	memcpy(sender_mac, a + 8, 6);
	if (g_ip && target_ip == g_ip) {
		arp_learn(sender_ip, sender_mac);
		if (op == 1) arp_send(2, sender_mac, sender_ip, sender_mac);
	} else if (op == 2 && arp_entry(sender_ip, 0)) {
		arp_learn(sender_ip, sender_mac);
	}
}

/* ── IPv4 ─────────────────────────────────────────────────────────────── */

/* The IPv4 packet is already in g_tx + 14 + 20 (payload_length bytes) */
static void ip_send(uint32_t dest, uint8_t protocol, int payload_length) {
	uint8_t* h = g_tx + 14;
	h[0] = 0x45; h[1] = 0;
	wr16(h + 2, (uint16_t)(20 + payload_length));
	wr16(h + 4, g_ip_id++);
	wr16(h + 6, 0x4000);          /* don't fragment */
	h[8] = 64; h[9] = protocol;
	wr16(h + 10, 0);
	wr_ip(h + 12, g_ip);
	wr_ip(h + 16, dest);
	wr16(h + 10, fold(sum_words(h, 20, 0)));
	int total = 20 + payload_length;

	if (dest == BROADCAST || (g_mask && (dest | g_mask) == BROADCAST)) {
		eth_send(k_broadcast_mac, ETH_IPV4, total);
		return;
	}
	uint32_t hop = ((dest & g_mask) == (g_ip & g_mask)) ? dest : g_gateway;
	if (!hop) return;
	arp_entry_t* e = arp_entry(hop, 1);
	if (e->valid) { eth_send(e->mac, ETH_IPV4, total); return; }
	/* Unknown: ask, and keep this packet until the answer comes */
	if (e->waiting) kfree(e->waiting);
	e->waiting = (uint8_t*)kmalloc((size_t)total);
	if (e->waiting) { memcpy(e->waiting, h, (size_t)total); e->waiting_length = total; }
	uint32_t now = timer_milliseconds();
	if (!e->asked || now - e->asked > 300) {
		e->asked = now ? now : 1;
		uint8_t zero[6] = { 0 };
		arp_send(1, zero, hop, k_broadcast_mac);
	}
}

static void icmp_input(uint32_t from, const uint8_t* p, int length);
static void udp_input(uint32_t from, const uint8_t* p, int length);
static void tcp_input(uint32_t from, const uint8_t* p, int length);

static void ip_input(const uint8_t* h, int length) {
	if (length < 20 || (h[0] >> 4) != 4) return;
	int header = (h[0] & 15) * 4;
	int total = rd16(h + 2);
	if (header < 20 || total > length || total < header) return;
	if (rd16(h + 6) & 0x3FFF) return;          /* fragments are not reassembled */
	uint32_t dest = rd_ip(h + 16), from = rd_ip(h + 12);
	if (g_ip && dest != g_ip && dest != BROADCAST && (dest | g_mask) != BROADCAST) return;
	const uint8_t* payload = h + header;
	int n = total - header;
	switch (h[9]) {
	case PROTO_ICMP: icmp_input(from, payload, n); break;
	case PROTO_UDP:  udp_input(from, payload, n); break;
	case PROTO_TCP:  tcp_input(from, payload, n); break;
	}
}

/* ── ICMP (ping) ──────────────────────────────────────────────────────── */

static uint16_t g_ping_sequence;
static uint32_t g_ping_from;
static int      g_ping_answered;

static void icmp_input(uint32_t from, const uint8_t* p, int length) {
	if (length < 8) return;
	if (p[0] == 8 && g_ip) {
		/* Echo request: answer with the same data */
		if (length > 1400) return;
		uint8_t* r = g_tx + 14 + 20;
		memcpy(r, p, (size_t)length);
		r[0] = 0;
		wr16(r + 2, 0);
		wr16(r + 2, fold(sum_words(r, length, 0)));
		ip_send(from, PROTO_ICMP, length);
	} else if (p[0] == 0 && rd16(p + 4) == 0x5249 && rd16(p + 6) == g_ping_sequence &&
	           from == g_ping_from) {
		g_ping_answered = 1;
	}
}

/* ── UDP ──────────────────────────────────────────────────────────────── */

#define DHCP_CLIENT 68
#define DHCP_SERVER 67
#define DNS_PORT    53

static void dhcp_input(const uint8_t* p, int length);
static void dns_input(const uint8_t* p, int length);
static uint16_t g_dns_port = 49200;

static void udp_send(uint32_t dest, uint16_t source_port, uint16_t dest_port, int length) {
	uint8_t* u = g_tx + 14 + 20;
	wr16(u, source_port);
	wr16(u + 2, dest_port);
	wr16(u + 4, (uint16_t)(8 + length));
	wr16(u + 6, 0);               /* checksum optional over IPv4 */
	ip_send(dest, PROTO_UDP, 8 + length);
}

static void udp_input(uint32_t from, const uint8_t* p, int length) {
	(void)from;
	if (length < 8) return;
	int n = rd16(p + 4);
	if (n < 8 || n > length) return;
	uint16_t port = rd16(p + 2);
	if (port == DHCP_CLIENT) dhcp_input(p + 8, n - 8);
	else if (port == g_dns_port) dns_input(p + 8, n - 8);
}

/* ── DHCP ─────────────────────────────────────────────────────────────── */

enum { DHCP_IDLE, DHCP_DISCOVERING, DHCP_REQUESTING, DHCP_BOUND };

static int      g_dhcp_state;
static uint32_t g_dhcp_xid;
static uint32_t g_dhcp_offer, g_dhcp_server;
static uint32_t g_dhcp_sent_at, g_dhcp_renew_at;

static void dhcp_send(int type) {
	uint8_t* d = g_tx + 14 + 20 + 8;
	memset(d, 0, 300);
	d[0] = 1; d[1] = 1; d[2] = 6;           /* request, Ethernet */
	wr32(d + 4, g_dhcp_xid);
	wr16(d + 10, 0x8000);                    /* answer by broadcast */
	if (g_dhcp_state == DHCP_BOUND) wr_ip(d + 12, g_ip);
	memcpy(d + 28, g_dev->mac, 6);
	wr32(d + 236, 0x63825363u);              /* magic cookie */
	uint8_t* o = d + 240;
	*o++ = 53; *o++ = 1; *o++ = (uint8_t)type;
	*o++ = 61; *o++ = 7; *o++ = 1; memcpy(o, g_dev->mac, 6); o += 6;
	if (type == 3 && g_dhcp_state != DHCP_BOUND) {
		*o++ = 50; *o++ = 4; wr_ip(o, g_dhcp_offer); o += 4;
		*o++ = 54; *o++ = 4; wr_ip(o, g_dhcp_server); o += 4;
	}
	*o++ = 12; *o++ = 5; memcpy(o, "ritos", 5); o += 5;
	*o++ = 55; *o++ = 3; *o++ = 1; *o++ = 3; *o++ = 6;   /* mask, router, DNS */
	*o++ = 255;
	int length = (int)(o - d);
	if (length < 300) length = 300;
	uint32_t saved = g_ip;
	if (g_dhcp_state != DHCP_BOUND) g_ip = 0;
	udp_send(BROADCAST, DHCP_CLIENT, DHCP_SERVER, length);
	g_ip = saved;
	g_dhcp_sent_at = timer_milliseconds();
}

static void dhcp_input(const uint8_t* d, int length) {
	if (length < 240 || d[0] != 2 || rd32(d + 4) != g_dhcp_xid || rd32(d + 236) != 0x63825363u) return;
	int type = 0;
	uint32_t mask = 0, router = 0, dns = 0, server = 0, lease = 3600;
	for (int i = 240; i < length; ) {
		uint8_t code = d[i];
		if (code == 255) break;
		if (code == 0) { i++; continue; }
		if (i + 1 >= length) break;
		int n = d[i + 1];
		const uint8_t* v = d + i + 2;
		if (i + 2 + n > length) break;
		if (code == 53 && n >= 1) type = v[0];
		else if (code == 1 && n >= 4) mask = rd_ip(v);
		else if (code == 3 && n >= 4) router = rd_ip(v);
		else if (code == 6 && n >= 4) dns = rd_ip(v);
		else if (code == 54 && n >= 4) server = rd_ip(v);
		else if (code == 51 && n >= 4) lease = rd32(v);
		i += 2 + n;
	}
	uint32_t offered = rd_ip(d + 16);
	if (type == 2 && g_dhcp_state == DHCP_DISCOVERING) {
		g_dhcp_offer = offered;
		g_dhcp_server = server;
		g_dhcp_state = DHCP_REQUESTING;
		dhcp_send(3);
	} else if (type == 5 && (g_dhcp_state == DHCP_REQUESTING || g_dhcp_state == DHCP_BOUND)) {
		int first = g_dhcp_state != DHCP_BOUND;
		g_ip = offered;
		g_mask = mask ? mask : htonl(0xFFFFFF00u);
		g_gateway = router;
		g_dns = dns ? dns : router;
		g_dhcp_state = DHCP_BOUND;
		if (lease < 60) lease = 60;
		if (lease > 86400) lease = 86400;
		g_dhcp_renew_at = timer_milliseconds() + lease * 500u;   /* half the lease */
		if (first) {
			char t[16];
			debug_log("net: address ");
			for (int k = 0; k < 4; k++) {
				format_decimal(t, ((uint8_t*)&g_ip)[k]);
				debug_log(t);
				if (k < 3) debug_log(".");
			}
			debug_log("\n");
		}
	} else if (type == 6 && g_dhcp_state == DHCP_REQUESTING) {
		g_dhcp_state = DHCP_DISCOVERING;    /* refused: start over */
	}
}

static void dhcp_tick(uint32_t now) {
	if (g_dhcp_state == DHCP_IDLE) {
		g_dhcp_xid = 0x52490000u ^ now ^ ((uint32_t)g_dev->mac[5] << 8);
		g_dhcp_state = DHCP_DISCOVERING;
		dhcp_send(1);
	} else if (g_dhcp_state == DHCP_DISCOVERING || g_dhcp_state == DHCP_REQUESTING) {
		if (now - g_dhcp_sent_at > 3000) {
			g_dhcp_state = DHCP_DISCOVERING;
			g_dhcp_xid++;
			dhcp_send(1);
		}
	} else if (g_dhcp_state == DHCP_BOUND && (int32_t)(now - g_dhcp_renew_at) > 0) {
		g_dhcp_renew_at = now + 60000;
		dhcp_send(3);
	}
}

/* ── DNS ──────────────────────────────────────────────────────────────── */

#define DNS_CACHE 16

typedef struct { char name[64]; uint32_t ip; uint32_t time; } dns_entry_t;

static dns_entry_t g_dns_cache[DNS_CACHE];
static int         g_dns_next;
static uint16_t    g_dns_id;
static uint32_t    g_dns_answer;
static int         g_dns_done;       /* 1 answered, -1 no such name */

static int same_name(const char* a, const char* b) {
	while (*a && *b) {
		char x = *a++, y = *b++;
		if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
		if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
		if (x != y) return 0;
	}
	return *a == *b;
}

static int skip_name(const uint8_t* p, int at, int length) {
	while (at < length) {
		uint8_t n = p[at];
		if (n == 0) return at + 1;
		if ((n & 0xC0) == 0xC0) return at + 2;
		at += n + 1;
	}
	return length;
}

static void dns_input(const uint8_t* p, int length) {
	if (length < 12 || rd16(p) != g_dns_id || !(p[2] & 0x80)) return;
	int questions = rd16(p + 4), answers = rd16(p + 6);
	if ((p[3] & 15) == 3) { g_dns_done = -1; return; }
	int at = 12;
	for (int i = 0; i < questions; i++) at = skip_name(p, at, length) + 4;
	for (int i = 0; i < answers && at < length; i++) {
		at = skip_name(p, at, length);
		if (at + 10 > length) return;
		uint16_t type = rd16(p + at), cls = rd16(p + at + 2);
		int n = rd16(p + at + 8);
		at += 10;
		if (at + n > length) return;
		if (type == 1 && cls == 1 && n == 4) {
			g_dns_answer = rd_ip(p + at);
			g_dns_done = 1;
			return;
		}
		at += n;
	}
	if (!g_dns_done) g_dns_done = -1;
}

static int dns_query(const char* host) {
	uint8_t* q = g_tx + 14 + 20 + 8;
	g_dns_id = (uint16_t)(g_dns_id * 7919u + timer_milliseconds() + 1);
	wr16(q, g_dns_id);
	wr16(q + 2, 0x0100);          /* recursion desired */
	wr16(q + 4, 1); wr16(q + 6, 0); wr16(q + 8, 0); wr16(q + 10, 0);
	int at = 12;
	const char* s = host;
	while (*s) {
		const char* dot = s;
		while (*dot && *dot != '.') dot++;
		int n = (int)(dot - s);
		if (n <= 0 || n > 63 || at + n + 6 > 300) return 0;
		q[at++] = (uint8_t)n;
		memcpy(q + at, s, (size_t)n);
		at += n;
		s = *dot ? dot + 1 : dot;
	}
	q[at++] = 0;
	wr16(q + at, 1); wr16(q + at + 2, 1);
	at += 4;
	g_dns_done = 0;
	udp_send(g_dns, g_dns_port, DNS_PORT, at);
	return 1;
}

static int parse_dotted(const char* s, uint32_t* out) {
	uint8_t b[4];
	for (int i = 0; i < 4; i++) {
		if (*s < '0' || *s > '9') return 0;
		int v = 0, digits = 0;
		while (*s >= '0' && *s <= '9') { v = v * 10 + (*s++ - '0'); if (++digits > 3) return 0; }
		if (v > 255) return 0;
		b[i] = (uint8_t)v;
		if (i < 3) { if (*s != '.') return 0; s++; }
	}
	if (*s) return 0;
	memcpy(out, b, 4);
	return 1;
}

/* ── TCP ──────────────────────────────────────────────────────────────── */

#define TCP_MAX      16
#define TCP_RX_SIZE  (64 * 1024)
#define TCP_TX_SIZE  (16 * 1024)
#define TCP_MSS      1460

#define TCP_FIN 0x01
#define TCP_SYN 0x02
#define TCP_RST 0x04
#define TCP_PSH 0x08
#define TCP_ACK 0x10

enum {
	TCP_FREE, TCP_SYN_SENT, TCP_ESTABLISHED, TCP_FIN_WAIT_1, TCP_FIN_WAIT_2,
	TCP_CLOSE_WAIT, TCP_LAST_ACK, TCP_TIME_WAIT, TCP_CLOSED
};

typedef struct {
	int      state;
	int      owner;              /* pid; 0 once the program let go */
	uint32_t remote;
	uint16_t remote_port, local_port;
	uint32_t snd_una, snd_nxt, iss;
	uint32_t snd_wnd;
	uint32_t rcv_nxt;
	uint32_t remote_mss;
	uint8_t* rx; int rx_head, rx_count;
	uint8_t* tx; int tx_head, tx_count;    /* tx_head: byte at snd_una */
	int      fin_wanted, fin_sent;
	int      peer_closed, error;
	uint32_t rto, retransmit_at, retries;
	uint32_t closing_since;
	int      window_was_small;
} tcp_t;

static tcp_t    g_tcp[TCP_MAX];
static uint16_t g_next_port = 49500;

static void tcp_free(tcp_t* c) {
	if (c->rx) kfree(c->rx);
	if (c->tx) kfree(c->tx);
	memset(c, 0, sizeof(*c));
}

static uint16_t tcp_window(tcp_t* c) {
	int free_bytes = TCP_RX_SIZE - c->rx_count;
	if (free_bytes > 65535) free_bytes = 65535;
	return (uint16_t)free_bytes;
}

static void tcp_segment(tcp_t* c, uint8_t flags, uint32_t seq, const uint8_t* data, int length) {
	uint8_t* t = g_tx + 14 + 20;
	int header = (flags & TCP_SYN) ? 24 : 20;
	wr16(t, c->local_port);
	wr16(t + 2, c->remote_port);
	wr32(t + 4, seq);
	wr32(t + 8, (flags & TCP_ACK) ? c->rcv_nxt : 0);
	t[12] = (uint8_t)((header / 4) << 4);
	t[13] = flags;
	wr16(t + 14, tcp_window(c));
	wr16(t + 16, 0);
	wr16(t + 18, 0);
	if (flags & TCP_SYN) { t[20] = 2; t[21] = 4; wr16(t + 22, TCP_MSS); }
	if (length) memcpy(t + header, data, (size_t)length);
	int total = header + length;
	/* Checksum over the pseudo header and the segment */
	uint8_t pseudo[12];
	wr_ip(pseudo, g_ip); wr_ip(pseudo + 4, c->remote);
	pseudo[8] = 0; pseudo[9] = PROTO_TCP; wr16(pseudo + 10, (uint16_t)total);
	uint32_t sum = sum_words(pseudo, 12, 0);
	wr16(t + 16, fold(sum_words(t, total, sum)));
	ip_send(c->remote, PROTO_TCP, total);
}

static void tcp_send_reset(uint32_t remote, const uint8_t* p, int length) {
	uint8_t flags = p[13];
	if (flags & TCP_RST) return;
	tcp_t fake;
	memset(&fake, 0, sizeof(fake));
	fake.remote = remote;
	fake.remote_port = rd16(p);
	fake.local_port = rd16(p + 2);
	int payload = length - (p[12] >> 4) * 4;
	if (flags & TCP_ACK) {
		tcp_segment(&fake, TCP_RST, rd32(p + 8), 0, 0);
	} else {
		fake.rcv_nxt = rd32(p + 4) + (uint32_t)payload + ((flags & TCP_SYN) ? 1 : 0) + ((flags & TCP_FIN) ? 1 : 0);
		fake.rx_count = TCP_RX_SIZE;
		tcp_segment(&fake, TCP_RST | TCP_ACK, 0, 0, 0);
	}
}

/* Send what the window allows: new data, then our FIN */
static void tcp_output(tcp_t* c) {
	if (c->state != TCP_ESTABLISHED && c->state != TCP_CLOSE_WAIT &&
	    c->state != TCP_FIN_WAIT_1 && c->state != TCP_LAST_ACK) return;
	uint32_t window = c->snd_wnd ? c->snd_wnd : 1;
	uint32_t mss = c->remote_mss ? c->remote_mss : 536;
	if (mss > TCP_MSS) mss = TCP_MSS;
	uint8_t chunk[TCP_MSS];
	for (;;) {
		uint32_t in_flight = c->snd_nxt - c->snd_una;
		if (c->fin_sent) in_flight--;
		int unsent = c->tx_count - (int)in_flight;
		if (unsent <= 0) break;
		if (in_flight >= window) break;
		uint32_t n = (uint32_t)unsent;
		if (n > mss) n = mss;
		if (n > window - in_flight) n = window - in_flight;
		int start = (c->tx_head + (int)in_flight) % TCP_TX_SIZE;
		for (uint32_t i = 0; i < n; i++) chunk[i] = c->tx[(start + (int)i) % TCP_TX_SIZE];
		tcp_segment(c, TCP_ACK | TCP_PSH, c->snd_nxt, chunk, (int)n);
		c->snd_nxt += n;
		if (!c->retransmit_at) c->retransmit_at = timer_milliseconds() + c->rto;
	}
	uint32_t in_flight = c->snd_nxt - c->snd_una;
	if (c->fin_wanted && !c->fin_sent && (int)in_flight >= c->tx_count) {
		tcp_segment(c, TCP_FIN | TCP_ACK, c->snd_nxt, 0, 0);
		c->snd_nxt++;
		c->fin_sent = 1;
		if (!c->retransmit_at) c->retransmit_at = timer_milliseconds() + c->rto;
	}
}

static void tcp_input(uint32_t from, const uint8_t* p, int length) {
	if (length < 20 || !g_ip) return;
	int header = (p[12] >> 4) * 4;
	if (header < 20 || header > length) return;
	uint16_t source = rd16(p), dest = rd16(p + 2);
	uint32_t seq = rd32(p + 4), ack = rd32(p + 8);
	uint8_t flags = p[13];
	uint32_t window = rd16(p + 14);
	const uint8_t* data = p + header;
	int data_length = length - header;

	tcp_t* c = 0;
	for (int i = 0; i < TCP_MAX; i++) {
		tcp_t* x = &g_tcp[i];
		if (x->state != TCP_FREE && x->state != TCP_CLOSED && x->remote == from &&
		    x->remote_port == source && x->local_port == dest) { c = x; break; }
	}
	if (!c) { tcp_send_reset(from, p, length); return; }

	if (c->state == TCP_SYN_SENT) {
		if ((flags & TCP_ACK) && ack != c->iss + 1) { tcp_send_reset(from, p, length); return; }
		if (flags & TCP_RST) { c->error = 1; c->state = TCP_CLOSED; return; }
		if ((flags & TCP_SYN) && (flags & TCP_ACK)) {
			c->rcv_nxt = seq + 1;
			c->snd_una = ack;
			c->snd_wnd = window;
			c->remote_mss = 536;
			for (int i = 20; i + 1 < header; ) {
				uint8_t kind = p[i];
				if (kind == 0) break;
				if (kind == 1) { i++; continue; }
				uint8_t n = p[i + 1];
				if (n < 2) break;
				if (kind == 2 && n == 4 && i + 4 <= header) c->remote_mss = rd16(p + i + 2);
				i += n;
			}
			c->state = TCP_ESTABLISHED;
			c->retransmit_at = 0;
			c->retries = 0;
			c->rto = 1000;
			tcp_segment(c, TCP_ACK, c->snd_nxt, 0, 0);
			tcp_output(c);
		}
		return;
	}

	if (flags & TCP_RST) {
		/* Only a reset inside the window counts */
		if (seq - c->rcv_nxt < 65536u || seq == c->rcv_nxt) {
			if (!c->peer_closed) c->error = 1;
			c->state = TCP_CLOSED;
		}
		return;
	}

	if (flags & TCP_ACK) {
		uint32_t acked = ack - c->snd_una;
		uint32_t outstanding = c->snd_nxt - c->snd_una;
		if (acked > 0 && acked <= outstanding) {
			uint32_t data_acked = acked;
			if (c->fin_sent && ack == c->snd_nxt) data_acked--;   /* the FIN */
			if ((int)data_acked > c->tx_count) data_acked = (uint32_t)c->tx_count;
			c->tx_head = (c->tx_head + (int)data_acked) % TCP_TX_SIZE;
			c->tx_count -= (int)data_acked;
			c->snd_una = ack;
			c->retries = 0;
			c->rto = 1000;
			c->retransmit_at = (c->snd_una == c->snd_nxt) ? 0 : timer_milliseconds() + c->rto;
			if (c->fin_sent && ack == c->snd_nxt) {
				if (c->state == TCP_FIN_WAIT_1) c->state = TCP_FIN_WAIT_2;
				else if (c->state == TCP_LAST_ACK) c->state = TCP_CLOSED;
			}
		}
		c->snd_wnd = window;
	}

	int need_ack = 0;
	if (data_length > 0) {
		need_ack = 1;
		if (seq == c->rcv_nxt && !c->peer_closed) {
			int room = TCP_RX_SIZE - c->rx_count;
			int n = data_length < room ? data_length : room;
			int tail = (c->rx_head + c->rx_count) % TCP_RX_SIZE;
			for (int i = 0; i < n; i++) c->rx[(tail + i) % TCP_RX_SIZE] = data[i];
			c->rx_count += n;
			c->rcv_nxt += (uint32_t)n;
			if (n < data_length) flags &= (uint8_t)~TCP_FIN;   /* its FIN comes again */
			if (tcp_window(c) < 4096) c->window_was_small = 1;
		}
	}
	if ((flags & TCP_FIN) && seq + (uint32_t)data_length == c->rcv_nxt && !c->peer_closed) {
		c->rcv_nxt++;
		c->peer_closed = 1;
		need_ack = 1;
		if (c->state == TCP_ESTABLISHED) c->state = TCP_CLOSE_WAIT;
		else if (c->state == TCP_FIN_WAIT_1 || c->state == TCP_FIN_WAIT_2) {
			c->state = TCP_TIME_WAIT;
			c->closing_since = timer_milliseconds();
		}
	} else if (flags & TCP_FIN) {
		need_ack = 1;
	}
	if (need_ack) tcp_segment(c, TCP_ACK, c->snd_nxt, 0, 0);
	tcp_output(c);
}

static void tcp_tick(uint32_t now) {
	for (int i = 0; i < TCP_MAX; i++) {
		tcp_t* c = &g_tcp[i];
		if (c->state == TCP_FREE) continue;
		if (c->state == TCP_CLOSED || c->state == TCP_TIME_WAIT) {
			if (!c->owner && (c->state == TCP_CLOSED || now - c->closing_since > 2000)) tcp_free(c);
			continue;
		}
		if (!c->owner && c->closing_since && now - c->closing_since > 15000) {
			/* Let go long ago and the other side never finished */
			if (c->state != TCP_SYN_SENT) tcp_segment(c, TCP_RST | TCP_ACK, c->snd_nxt, 0, 0);
			tcp_free(c);
			continue;
		}
		if (c->retransmit_at && (int32_t)(now - c->retransmit_at) >= 0) {
			if (++c->retries > 8) {
				c->error = 1;
				c->state = TCP_CLOSED;
				continue;
			}
			c->rto = c->rto < 8000 ? c->rto * 2 : 8000;
			c->retransmit_at = now + c->rto;
			if (c->state == TCP_SYN_SENT) {
				tcp_segment(c, TCP_SYN, c->iss, 0, 0);
			} else {
				/* Go back to the oldest unacknowledged byte */
				c->snd_nxt = c->snd_una;
				if (c->fin_sent) c->fin_sent = 0;
				tcp_output(c);
			}
		}
		/* The program made room after the window ran low: say so */
		if (c->window_was_small && tcp_window(c) >= 16384 && c->state != TCP_SYN_SENT) {
			c->window_was_small = 0;
			tcp_segment(c, TCP_ACK, c->snd_nxt, 0, 0);
		}
	}
}

/* ── The network thread ───────────────────────────────────────────────── */

static int g_link;

static void network_thread(void* argument) {
	(void)argument;
	uint32_t last_tick = 0;
	for (;;) {
		int busy = 0;
		int flag = irq_save();
		for (int i = 0; i < 64; i++) {
			int n = g_dev->receive(g_dev, g_rx, sizeof(g_rx));
			if (n == 0) break;
			busy = 1;
			if (n < 14) continue;
			g_received++;
			uint16_t type = rd16(g_rx + 12);
			if (type == ETH_ARP) arp_input(g_rx + 14, n - 14);
			else if (type == ETH_IPV4) ip_input(g_rx + 14, n - 14);
		}
		uint32_t now = timer_milliseconds();
		if (now - last_tick >= 20) {
			last_tick = now;
			int link = g_dev->link_up(g_dev);
			if (link && !g_link) debug_log("net: link up\n");
			if (!link && g_link) {
				debug_log("net: link down\n");
				g_dhcp_state = DHCP_IDLE;
				g_ip = 0;
			}
			g_link = link;
			if (link) dhcp_tick(now);
			tcp_tick(now);
		}
		int active = 0;
		for (int i = 0; i < TCP_MAX; i++) if (g_tcp[i].state != TCP_FREE) active = 1;
		irq_restore(flag);
		if (busy) scheduler_yield();
		else scheduler_sleep_ms(active ? 1 : 10);
	}
}

void net_init(void) {
	/* The first card found is used */
	if (!e1000_probe() && !pcnet_probe() && !rtl8139_probe()) {
		debug_log("net: no supported network card\n");
		return;
	}
	thread_create_kernel("network", network_thread, 0);
}

/* ── Program interface ────────────────────────────────────────────────── */

int net_info(net_info_t* out) {
	memset(out, 0, sizeof(*out));
	if (!g_dev) return 0;
	int flag = irq_save();
	out->present = 1;
	out->link = g_link;
	out->configured = g_dhcp_state == DHCP_BOUND;
	out->wireless = g_dev->wireless;
	memcpy(out->mac, g_dev->mac, 6);
	out->address = g_ip;
	out->netmask = g_mask;
	out->gateway = g_gateway;
	out->dns = g_dns;
	int i = 0;
	while (g_dev->name[i] && i < (int)sizeof(out->adapter) - 1) { out->adapter[i] = g_dev->name[i]; i++; }
	out->sent = g_sent;
	out->received = g_received;
	irq_restore(flag);
	return 1;
}

static int wait_configured(int timeout_ms) {
	uint32_t start = timer_milliseconds();
	while (!g_dev || g_dhcp_state != DHCP_BOUND) {
		if (!g_dev || (int)(timer_milliseconds() - start) > timeout_ms) return 0;
		scheduler_sleep_ms(20);
	}
	return 1;
}

int net_resolve(const char* host, uint32_t* address) {
	if (!host || !*host) return -1;
	if (parse_dotted(host, address)) return 0;
	char name[64];
	int n = 0;
	while (host[n] && n < 63) { name[n] = host[n]; n++; }
	name[n] = '\0';
	if (host[n]) return -1;
	if (same_name(name, "localhost")) { *address = htonl(0x7F000001u); return 0; }

	int flag = irq_save();
	for (int i = 0; i < DNS_CACHE; i++) {
		if (g_dns_cache[i].ip && same_name(g_dns_cache[i].name, name) &&
		    timer_milliseconds() - g_dns_cache[i].time < 300000) {
			*address = g_dns_cache[i].ip;
			irq_restore(flag);
			return 0;
		}
	}
	irq_restore(flag);
	if (!wait_configured(8000) || !g_dns) return -1;

	for (int attempt = 0; attempt < 3; attempt++) {
		flag = irq_save();
		g_dns_port++;
		if (g_dns_port > 49400) g_dns_port = 49200;
		int sent = dns_query(name);
		irq_restore(flag);
		if (!sent) return -1;
		uint32_t start = timer_milliseconds();
		while (timer_milliseconds() - start < 1500) {
			if (g_dns_done) break;
			scheduler_sleep_ms(5);
		}
		flag = irq_save();
		int done = g_dns_done;
		uint32_t ip = g_dns_answer;
		irq_restore(flag);
		if (done == 1) {
			flag = irq_save();
			dns_entry_t* e = &g_dns_cache[g_dns_next];
			g_dns_next = (g_dns_next + 1) % DNS_CACHE;
			memcpy(e->name, name, (size_t)n + 1);
			e->ip = ip;
			e->time = timer_milliseconds();
			irq_restore(flag);
			*address = ip;
			return 0;
		}
		if (done == -1) return -1;
	}
	return -1;
}

static tcp_t* handle_conn(int handle) {
	if (handle < 1 || handle > TCP_MAX) return 0;
	tcp_t* c = &g_tcp[handle - 1];
	if (c->state == TCP_FREE || c->owner != scheduler_current_pid()) return 0;
	return c;
}

int net_connect(uint32_t address, int port, int timeout_ms) {
	if (port <= 0 || port > 65535) return -1;
	if (timeout_ms <= 0) timeout_ms = 10000;
	if (!wait_configured(timeout_ms)) return -1;
	int flag = irq_save();
	tcp_t* c = 0;
	int index = 0;
	for (int i = 0; i < TCP_MAX; i++) if (g_tcp[i].state == TCP_FREE) { c = &g_tcp[i]; index = i; break; }
	if (!c) { irq_restore(flag); return -1; }
	memset(c, 0, sizeof(*c));
	c->rx = (uint8_t*)kmalloc(TCP_RX_SIZE);
	c->tx = (uint8_t*)kmalloc(TCP_TX_SIZE);
	if (!c->rx || !c->tx) { tcp_free(c); irq_restore(flag); return -1; }
	c->owner = scheduler_current_pid();
	c->remote = address;
	c->remote_port = (uint16_t)port;
	c->local_port = g_next_port++;
	if (g_next_port > 60000) g_next_port = 49500;
	c->iss = timer_milliseconds() * 2654435761u + (uint32_t)c->local_port;
	c->snd_una = c->iss;
	c->snd_nxt = c->iss + 1;
	c->rto = 1000;
	c->retransmit_at = timer_milliseconds() + c->rto;
	c->state = TCP_SYN_SENT;
	tcp_segment(c, TCP_SYN, c->iss, 0, 0);
	irq_restore(flag);

	uint32_t start = timer_milliseconds();
	for (;;) {
		flag = irq_save();
		int state = c->state;
		irq_restore(flag);
		if (state == TCP_ESTABLISHED) return index + 1;
		if (state != TCP_SYN_SENT || (int)(timer_milliseconds() - start) > timeout_ms) break;
		scheduler_sleep_ms(5);
	}
	flag = irq_save();
	tcp_free(c);
	irq_restore(flag);
	return -1;
}

int net_send(int handle, const void* data, int length) {
	const uint8_t* bytes = (const uint8_t*)data;
	int done = 0;
	uint32_t start = timer_milliseconds();
	while (done < length) {
		int flag = irq_save();
		tcp_t* c = handle_conn(handle);
		if (!c || c->error || c->fin_wanted ||
		    (c->state != TCP_ESTABLISHED && c->state != TCP_CLOSE_WAIT)) {
			irq_restore(flag);
			return done ? done : -1;
		}
		int room = TCP_TX_SIZE - c->tx_count;
		int n = length - done < room ? length - done : room;
		int tail = (c->tx_head + c->tx_count) % TCP_TX_SIZE;
		for (int i = 0; i < n; i++) c->tx[(tail + i) % TCP_TX_SIZE] = bytes[done + i];
		c->tx_count += n;
		done += n;
		tcp_output(c);
		irq_restore(flag);
		if (done < length) {
			if (timer_milliseconds() - start > 30000) break;
			scheduler_sleep_ms(5);
		}
	}
	return done;
}

int net_receive(int handle, void* out, int max, int timeout_ms) {
	uint8_t* bytes = (uint8_t*)out;
	uint32_t start = timer_milliseconds();
	for (;;) {
		int flag = irq_save();
		tcp_t* c = handle_conn(handle);
		if (!c) { irq_restore(flag); return -1; }
		if (c->rx_count > 0) {
			int n = c->rx_count < max ? c->rx_count : max;
			for (int i = 0; i < n; i++) bytes[i] = c->rx[(c->rx_head + i) % TCP_RX_SIZE];
			c->rx_head = (c->rx_head + n) % TCP_RX_SIZE;
			c->rx_count -= n;
			irq_restore(flag);
			return n;
		}
		int ended = c->peer_closed || c->state == TCP_CLOSED;
		int error = c->error;
		irq_restore(flag);
		if (error) return -1;
		if (ended) return 0;
		if (timeout_ms >= 0 && (int)(timer_milliseconds() - start) >= timeout_ms) return -2;
		scheduler_sleep_ms(2);
	}
}

int net_close(int handle) {
	int flag = irq_save();
	tcp_t* c = handle_conn(handle);
	if (!c) { irq_restore(flag); return -1; }
	c->owner = 0;
	c->closing_since = timer_milliseconds();
	if (c->state == TCP_ESTABLISHED) { c->state = TCP_FIN_WAIT_1; c->fin_wanted = 1; tcp_output(c); }
	else if (c->state == TCP_CLOSE_WAIT) { c->state = TCP_LAST_ACK; c->fin_wanted = 1; tcp_output(c); }
	else if (c->state == TCP_SYN_SENT || c->state == TCP_CLOSED) tcp_free(c);
	irq_restore(flag);
	return 0;
}

void net_process_exited(int pid) {
	if (pid <= 0) return;
	for (int i = 0; i < TCP_MAX; i++) {
		int flag = irq_save();
		tcp_t* c = &g_tcp[i];
		if (c->state != TCP_FREE && c->owner == pid) {
			c->owner = 0;
			c->closing_since = timer_milliseconds();
			if (c->state == TCP_ESTABLISHED || c->state == TCP_CLOSE_WAIT) {
				c->state = c->state == TCP_ESTABLISHED ? TCP_FIN_WAIT_1 : TCP_LAST_ACK;
				c->fin_wanted = 1;
				tcp_output(c);
			} else if (c->state == TCP_SYN_SENT || c->state == TCP_CLOSED) {
				tcp_free(c);
			}
		}
		irq_restore(flag);
	}
}

int net_ping(uint32_t address, int timeout_ms) {
	if (!wait_configured(3000)) return -1;
	int flag = irq_save();
	g_ping_sequence++;
	g_ping_from = address;
	g_ping_answered = 0;
	uint8_t* p = g_tx + 14 + 20;
	p[0] = 8; p[1] = 0;
	wr16(p + 2, 0);
	wr16(p + 4, 0x5249);
	wr16(p + 6, g_ping_sequence);
	for (int i = 0; i < 32; i++) p[8 + i] = (uint8_t)('a' + i % 23);
	wr16(p + 2, fold(sum_words(p, 40, 0)));
	uint32_t start = timer_milliseconds();
	ip_send(address, PROTO_ICMP, 40);
	irq_restore(flag);
	if (timeout_ms <= 0) timeout_ms = 3000;
	while ((int)(timer_milliseconds() - start) < timeout_ms) {
		if (g_ping_answered) return (int)(timer_milliseconds() - start);
		scheduler_sleep_ms(1);
	}
	return -1;
}
