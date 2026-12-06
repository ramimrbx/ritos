// SPDX-License-Identifier: GPL-2.0-only
/*
 * AMD PCnet Ethernet driver (Am79C970A PCnet-PCI II, Am79C973 PCnet-FAST III).
 *
 * VirtualBox gives this card ("PCnet-FAST III") to virtual machines of type
 * Other, and QEMU offers it as "pcnet". The card is run in 32-bit mode
 * (software style 2) with two rings of 16-byte descriptors and is polled
 * by the network thread.
 */
#include <kernel/net.h>
#include <kernel/pci.h>
#include <kernel/memory.h>
#include <kernel/string.h>
#include <kernel/debug_log.h>
#include <kernel/input_output.h>
#include <kernel/interrupts.h>

#define RDP   0x10
#define RAP   0x14
#define RESET 0x18
#define BDP   0x1C

#define RX_COUNT 32          /* powers of two: the rings are given as log2 */
#define TX_COUNT 16
#define RX_LOG2  5
#define TX_LOG2  4
#define BUFFER   1544

#define OWN (1u << 31)
#define ERR (1u << 30)
#define STP (1u << 25)
#define ENP (1u << 24)

typedef struct {
	uint32_t address;
	uint32_t flags;          /* OWN, ERR, STP, ENP, 0xF000 | -length */
	uint32_t misc;           /* rx: message length */
	uint32_t reserved;
} __attribute__((packed)) descriptor_t;

typedef struct {
	uint16_t mode;
	uint8_t  rlen;
	uint8_t  tlen;
	uint8_t  mac[6];
	uint16_t reserved;
	uint8_t  filter[8];
	uint32_t rx_ring;
	uint32_t tx_ring;
} __attribute__((packed)) init_block_t;

static uint16_t g_io;
static descriptor_t* g_rx;
static descriptor_t* g_tx;
static uint8_t* g_rx_buffers;
static uint8_t* g_tx_buffers;
static int g_rx_next, g_tx_next;
static net_device_t g_dev;

static uint32_t csr_read(uint32_t index) { outl(g_io + RAP, index); return inl(g_io + RDP); }
static void csr_write(uint32_t index, uint32_t value) { outl(g_io + RAP, index); outl(g_io + RDP, value); }
static uint32_t bcr_read(uint32_t index) { outl(g_io + RAP, index); return inl(g_io + BDP); }
static void bcr_write(uint32_t index, uint32_t value) { outl(g_io + RAP, index); outl(g_io + BDP, value); }

static void* dma_alloc(uint32_t size, uint32_t align) {
	uint8_t* raw = (uint8_t*)kmalloc(size + align);
	if (!raw) return 0;
	uint32_t a = ((uint32_t)raw + align - 1) & ~(align - 1);
	memset((void*)a, 0, size);
	return (void*)a;
}

static uint32_t length_field(int length) {
	return (uint32_t)(-length) & 0x0FFFu;
}

static int pcnet_send(net_device_t* dev, const void* frame, int length) {
	(void)dev;
	if (length <= 0 || length > BUFFER) return 0;
	int flag = irq_save();
	descriptor_t* d = &g_tx[g_tx_next];
	if (d->flags & OWN) { irq_restore(flag); return 0; }      /* ring full */
	uint8_t* buffer = g_tx_buffers + g_tx_next * BUFFER;
	memcpy(buffer, frame, (size_t)length);
	if (length < 60) { memset(buffer + length, 0, (size_t)(60 - length)); length = 60; }
	d->address = (uint32_t)buffer;
	d->misc = 0;
	__asm__ volatile("" ::: "memory");
	d->flags = OWN | STP | ENP | 0xF000u | length_field(length);
	g_tx_next = (g_tx_next + 1) % TX_COUNT;
	csr_write(0, 0x0008);                    /* transmit now */
	irq_restore(flag);
	return 1;
}

static int pcnet_receive(net_device_t* dev, void* out, int max) {
	(void)dev;
	descriptor_t* d = &g_rx[g_rx_next];
	if (d->flags & OWN) return 0;
	int ok = (d->flags & STP) && (d->flags & ENP) && !(d->flags & ERR);
	int length = (int)(d->misc & 0x0FFF) - 4;        /* without the FCS */
	if (ok && length > 0 && length <= max)
		memcpy(out, g_rx_buffers + g_rx_next * BUFFER, (size_t)length);
	else
		ok = 0;
	d->misc = 0;
	__asm__ volatile("" ::: "memory");
	d->flags = OWN | 0xF000u | length_field(BUFFER);
	g_rx_next = (g_rx_next + 1) % RX_COUNT;
	return ok ? length : -1;
}

static int pcnet_link_up(net_device_t* dev) {
	(void)dev;
	/* Not every PCnet model reports the link the same way; the stack
	 * finds out from DHCP whether anything answers */
	return 1;
}

typedef struct { pci_device_t dev; int found; } probe_t;

static int visit(const pci_device_t* d, void* context) {
	probe_t* p = (probe_t*)context;
	if (d->vendor == 0x1022 && (d->device == 0x2000 || d->device == 0x2001)) {
		p->dev = *d; p->found = 1;
		return 1;
	}
	return 0;
}

int pcnet_probe(void) {
	probe_t p;
	memset(&p, 0, sizeof(p));
	pci_scan(visit, &p);
	if (!p.found) return 0;
	int is_io = 0;
	uint32_t base = pci_bar(&p.dev, 0, &is_io);
	if (!base || !is_io) { debug_log("pcnet: no I/O ports\n"); return 0; }
	g_io = (uint16_t)base;
	pci_enable(&p.dev);

	/* Reset (16-bit and 32-bit reset registers), then enter 32-bit mode */
	(void)inl(g_io + RESET);
	(void)inw(g_io + 0x14);
	for (volatile int i = 0; i < 100000; i++) { }
	outl(g_io + RDP, 0);
	/* Software style 2: 32-bit descriptors */
	bcr_write(20, (bcr_read(20) & ~0xFFu) | 2u);

	uint32_t a = inl(g_io + 0), b = inl(g_io + 4);
	uint8_t* mac = g_dev.mac;
	mac[0] = (uint8_t)a; mac[1] = (uint8_t)(a >> 8); mac[2] = (uint8_t)(a >> 16);
	mac[3] = (uint8_t)(a >> 24); mac[4] = (uint8_t)b; mac[5] = (uint8_t)(b >> 8);

	g_rx = (descriptor_t*)dma_alloc(RX_COUNT * sizeof(descriptor_t), 16);
	g_tx = (descriptor_t*)dma_alloc(TX_COUNT * sizeof(descriptor_t), 16);
	g_rx_buffers = (uint8_t*)dma_alloc(RX_COUNT * BUFFER, 16);
	g_tx_buffers = (uint8_t*)dma_alloc(TX_COUNT * BUFFER, 16);
	init_block_t* init = (init_block_t*)dma_alloc(sizeof(init_block_t), 16);
	if (!g_rx || !g_tx || !g_rx_buffers || !g_tx_buffers || !init) { debug_log("pcnet: out of memory\n"); return 0; }
	for (int i = 0; i < RX_COUNT; i++) {
		g_rx[i].address = (uint32_t)(g_rx_buffers + i * BUFFER);
		g_rx[i].flags = OWN | 0xF000u | length_field(BUFFER);
	}
	for (int i = 0; i < TX_COUNT; i++) g_tx[i].address = (uint32_t)(g_tx_buffers + i * BUFFER);

	init->mode = 0;
	init->rlen = RX_LOG2 << 4;
	init->tlen = TX_LOG2 << 4;
	memcpy(init->mac, mac, 6);
	init->rx_ring = (uint32_t)g_rx;
	init->tx_ring = (uint32_t)g_tx;

	csr_write(1, (uint32_t)init & 0xFFFF);
	csr_write(2, (uint32_t)init >> 16);
	csr_write(3, 0x5F00);                     /* mask interrupt sources: polled */
	csr_write(4, csr_read(4) | 0x0C00);       /* pad short frames, DMA plus */
	csr_write(0, 0x0001);                     /* initialise */
	int done = 0;
	for (int i = 0; i < 1000000; i++) if (csr_read(0) & 0x0100) { done = 1; break; }
	if (!done) { debug_log("pcnet: initialisation did not finish\n"); return 0; }
	csr_write(0, 0x0102);                     /* clear IDON, start */

	g_dev.name = p.dev.device == 0x2001 ? "AMD PCnet-PCI (Am79C978)" : "AMD PCnet-FAST III (Am79C973)";
	g_dev.send = pcnet_send;
	g_dev.receive = pcnet_receive;
	g_dev.link_up = pcnet_link_up;
	debug_log("pcnet: ");
	debug_log(g_dev.name);
	debug_log(" ready\n");
	net_register(&g_dev);
	return 1;
}
