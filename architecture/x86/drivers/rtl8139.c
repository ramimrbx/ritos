// SPDX-License-Identifier: GPL-2.0-only
/*
 * Realtek RTL8139 Fast Ethernet driver (QEMU "rtl8139", many older PCs).
 *
 * Received frames land one after another in a single ring buffer; frames
 * to send go through four transmit slots.
 */
#include <kernel/net.h>
#include <kernel/pci.h>
#include <kernel/memory.h>
#include <kernel/string.h>
#include <kernel/debug_log.h>
#include <kernel/input_output.h>
#include <kernel/interrupts.h>

#define REG_TSD(n)   (0x10 + 4 * (n))
#define REG_TSAD(n)  (0x20 + 4 * (n))
#define REG_RBSTART  0x30
#define REG_CR       0x37
#define REG_CAPR     0x38
#define REG_IMR      0x3C
#define REG_ISR      0x3E
#define REG_TCR      0x40
#define REG_RCR      0x44
#define REG_CONFIG1  0x52
#define REG_MSR      0x58

#define RX_SIZE      8192
#define TX_BUFFER    1792

static uint16_t g_io;
static uint8_t* g_rx;
static uint8_t* g_tx[4];
static int g_tx_next;
static uint32_t g_rx_offset;
static net_device_t g_dev;

static void* dma_alloc(uint32_t size, uint32_t align) {
	uint8_t* raw = (uint8_t*)kmalloc(size + align);
	if (!raw) return 0;
	uint32_t a = ((uint32_t)raw + align - 1) & ~(align - 1);
	memset((void*)a, 0, size);
	return (void*)a;
}

static int rtl_send(net_device_t* dev, const void* frame, int length) {
	(void)dev;
	if (length <= 0 || length > TX_BUFFER) return 0;
	int flag = irq_save();
	int slot = g_tx_next;
	uint32_t status = inl(g_io + REG_TSD(slot));
	/* OWN (bit 13) is set once the card has copied the frame out */
	if (!(status & (1u << 13)) && (status & 0x1FFF)) { irq_restore(flag); return 0; }
	memcpy(g_tx[slot], frame, (size_t)length);
	if (length < 60) { memset(g_tx[slot] + length, 0, (size_t)(60 - length)); length = 60; }
	outl(g_io + REG_TSAD(slot), (uint32_t)g_tx[slot]);
	outl(g_io + REG_TSD(slot), (uint32_t)length);
	g_tx_next = (g_tx_next + 1) % 4;
	irq_restore(flag);
	return 1;
}

static int rtl_receive(net_device_t* dev, void* out, int max) {
	(void)dev;
	if (inb(g_io + REG_CR) & 1) return 0;          /* buffer empty */
	uint8_t* p = g_rx + g_rx_offset;
	uint16_t status = (uint16_t)(p[0] | (p[1] << 8));
	uint16_t length = (uint16_t)(p[2] | (p[3] << 8));
	int ok = (status & 1) && length >= 18 && length <= 1600;
	int n = length - 4;
	if (ok && n <= max) memcpy(out, p + 4, (size_t)n);
	else ok = 0;
	g_rx_offset = (g_rx_offset + length + 4 + 3) & ~3u;
	if (g_rx_offset >= RX_SIZE) g_rx_offset -= RX_SIZE;
	outw(g_io + REG_CAPR, (uint16_t)(g_rx_offset - 16));
	outw(g_io + REG_ISR, 0xFFFF);
	if (!(status & 1) || length > 1600) {
		/* Out of step with the card: start the receiver again */
		outb(g_io + REG_CR, 0x04);
		outb(g_io + REG_CR, 0x0C);
		g_rx_offset = 0;
		return -1;
	}
	return ok ? n : -1;
}

static int rtl_link_up(net_device_t* dev) {
	(void)dev;
	return !(inb(g_io + REG_MSR) & 0x04);
}

typedef struct { pci_device_t dev; int found; } probe_t;

static int visit(const pci_device_t* d, void* context) {
	probe_t* p = (probe_t*)context;
	if ((d->vendor == 0x10EC && (d->device == 0x8139 || d->device == 0x8138)) ||
	    (d->vendor == 0x1186 && d->device == 0x1300)) {
		p->dev = *d; p->found = 1;
		return 1;
	}
	return 0;
}

int rtl8139_probe(void) {
	probe_t p;
	memset(&p, 0, sizeof(p));
	pci_scan(visit, &p);
	if (!p.found) return 0;
	int is_io = 0;
	uint32_t base = pci_bar(&p.dev, 0, &is_io);
	if (!base || !is_io) return 0;
	g_io = (uint16_t)base;
	pci_enable(&p.dev);

	outb(g_io + REG_CONFIG1, 0);                 /* power on */
	outb(g_io + REG_CR, 0x10);                   /* reset */
	for (int i = 0; i < 1000000 && (inb(g_io + REG_CR) & 0x10); i++) { }

	g_rx = (uint8_t*)dma_alloc(RX_SIZE + 16 + 2048, 16);
	for (int i = 0; i < 4; i++) g_tx[i] = (uint8_t*)dma_alloc(TX_BUFFER, 16);
	if (!g_rx || !g_tx[3]) return 0;
	outl(g_io + REG_RBSTART, (uint32_t)g_rx);
	outw(g_io + REG_IMR, 0);                     /* polled */
	outw(g_io + REG_ISR, 0xFFFF);
	outl(g_io + REG_RCR, 0x0E | (1u << 7));       /* broadcast, multicast, ours; wrap */
	outl(g_io + REG_TCR, 0x03000700);             /* standard gap, max DMA burst */
	outb(g_io + REG_CR, 0x0C);                   /* receiver and transmitter on */
	g_rx_offset = 0;
	outw(g_io + REG_CAPR, (uint16_t)(0 - 16));

	for (int i = 0; i < 6; i++) g_dev.mac[i] = inb(g_io + (uint16_t)i);
	g_dev.name = "Realtek RTL8139";
	g_dev.send = rtl_send;
	g_dev.receive = rtl_receive;
	g_dev.link_up = rtl_link_up;
	debug_log("rtl8139: ready\n");
	net_register(&g_dev);
	return 1;
}
