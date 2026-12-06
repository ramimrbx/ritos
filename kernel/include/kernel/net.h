/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef KERNEL_NET_H
#define KERNEL_NET_H

/*
 * Networking. A network card driver registers a net_device; the stack in
 * kernel/net/ (Ethernet, ARP, IPv4, ICMP, UDP, DHCP, DNS, TCP) runs in its
 * own kernel thread and gives programs TCP connections through the RitOS API.
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct net_device {
	const char* name;            /* "Intel PRO/1000" ... */
	uint8_t     mac[6];
	int         wireless;
	/* Queue one Ethernet frame; 0 when the card has no room */
	int  (*send)(struct net_device* dev, const void* frame, int length);
	/* Copy the next received frame into buffer; 0 when none waiting */
	int  (*receive)(struct net_device* dev, void* buffer, int max);
	int  (*link_up)(struct net_device* dev);
	void* driver;
} net_device_t;

void net_register(net_device_t* dev);

/* Find network cards and start the stack (call once at boot) */
void net_init(void);

/* Card drivers */
int e1000_probe(void);
int pcnet_probe(void);
int rtl8139_probe(void);

/* ── Program interface (all IPv4 addresses in network byte order) ─────── */

typedef struct {
	int      present;            /* a network card was found          */
	int      link;               /* cable / link up                   */
	int      configured;         /* has an address (DHCP done)        */
	int      wireless;
	uint8_t  mac[6];
	uint8_t  pad[2];
	uint32_t address, netmask, gateway, dns;
	char     adapter[48];
	uint32_t sent, received;     /* frames                            */
} net_info_t;

int net_info(net_info_t* out);
int net_resolve(const char* host, uint32_t* address);   /* 0 ok */
int net_connect(uint32_t address, int port, int timeout_ms);   /* handle > 0 */
int net_send(int handle, const void* data, int length);
/* > 0 bytes, 0 the other side closed, -1 error, -2 nothing within timeout */
int net_receive(int handle, void* out, int max, int timeout_ms);
int net_close(int handle);
int net_ping(uint32_t address, int timeout_ms);          /* ms or -1 */
void net_process_exited(int pid);

#ifdef __cplusplus
}
#endif

#endif
