// SPDX-License-Identifier: GPL-2.0-only
/*
 * Intel PRO/1000 (e1000) Ethernet driver.
 *
 * The 8254x family is what QEMU and VirtualBox show by default, and the
 * same legacy descriptor rings also run the 82574 and many real boards.
 * Frames are moved by DMA through two rings of 2 KiB buffers; the network
 * thread polls them, so no interrupt line is needed.
 */
#include <kernel/net.h>
#include <kernel/pci.h>
#include <kernel/memory.h>
#include <kernel/string.h>
#include <kernel/debug_log.h>
#include <kernel/virtual_memory.h>
#include <kernel/interrupts.h>

#define REG_CTRL    0x0000
#define REG_STATUS  0x0008
#define REG_EERD    0x0014
#define REG_ICR     0x00C0
#define REG_IMC     0x00D8
#define REG_RCTL    0x0100
#define REG_TCTL    0x0400
#define REG_TIPG    0x0410
#define REG_RDBAL   0x2800
#define REG_RDBAH   0x2804
#define REG_RDLEN   0x2808
#define REG_RDH     0x2810
#define REG_RDT     0x2818
#define REG_TDBAL   0x3800
#define REG_TDBAH   0x3804
#define REG_TDLEN   0x3808
#define REG_TDH     0x3810
#define REG_TDT     0x3818
#define REG_MTA     0x5200
#define REG_RAL     0x5400
#define REG_RAH     0x5404

#define CTRL_SLU    (1u << 6)
#define CTRL_ASDE   (1u << 5)
#define CTRL_RST    (1u << 26)

#define RCTL_EN     (1u << 1)
#define RCTL_BAM    (1u << 15)
#define RCTL_SECRC  (1u << 26)

#define TCTL_EN     (1u << 1)
#define TCTL_PSP    (1u << 3)

#define RX_COUNT    32
#define TX_COUNT    32
#define BUFFER_SIZE 2048

typedef struct {
	uint64_t address;
	uint16_t length;
	uint16_t checksum;
	uint8_t  status;
	uint8_t  errors;
	uint16_t special;
} __attribute__((packed)) rx_desc_t;

typedef struct {
	uint64_t address;
	uint16_t length;
	uint8_t  cso;
	uint8_t  command;
	uint8_t  status;
	uint8_t  css;
	uint16_t special;
} __attribute__((packed)) tx_desc_t;

typedef struct {
	volatile uint8_t* regs;
	rx_desc_t* rx;
	tx_desc_t* tx;
	uint8_t*   rx_buffers;
	uint8_t*   tx_buffers;
	int        rx_next;
	int        tx_next;
} e1000_t;

static e1000_t      g_card;
static net_device_t g_dev;

static inline uint32_t rd(e1000_t* c, uint32_t reg) { return *(volatile uint32_t*)(c->regs + reg); }
static inline void wr(e1000_t* c, uint32_t reg, uint32_t v) { *(volatile uint32_t*)(c->regs + reg) = v; }

/* Memory the card reaches by DMA: the kernel heap is identity mapped */
static void* dma_alloc(uint32_t size, uint32_t align) {
	uint8_t* raw = (uint8_t*)kmalloc(size + align);
	if (!raw) return 0;
	uint32_t a = ((uint32_t)raw + align - 1) & ~(align - 1);
	memset((void*)a, 0, size);
	return (void*)a;
}

static uint16_t eeprom_read(e1000_t* c, uint8_t word) {
	/* 8254x: address at bit 8, done at bit 4; 82574 and later: 2 / 1 */
	wr(c, REG_EERD, 1u | ((uint32_t)word << 8));
	for (int i = 0; i < 100000; i++) {
		uint32_t v = rd(c, REG_EERD);
		if (v & (1u << 4)) return (uint16_t)(v >> 16);
	}
	wr(c, REG_EERD, 1u | ((uint32_t)word << 2));
	for (int i = 0; i < 100000; i++) {
		uint32_t v = rd(c, REG_EERD);
		if (v & (1u << 1)) return (uint16_t)(v >> 16);
	}
	return 0;
}

static int e1000_send(net_device_t* dev, const void* frame, int length) {
	e1000_t* c = (e1000_t*)dev->driver;
	if (length <= 0 || length > BUFFER_SIZE) return 0;
	int flag = irq_save();
	tx_desc_t* d = &c->tx[c->tx_next];
	if (d->command && !(d->status & 1)) { irq_restore(flag); return 0; }  /* ring full */
	uint8_t* buffer = c->tx_buffers + c->tx_next * BUFFER_SIZE;
	memcpy(buffer, frame, (size_t)length);
	if (length < 60) { memset(buffer + length, 0, (size_t)(60 - length)); length = 60; }
	d->address = (uint32_t)buffer;
	d->length  = (uint16_t)length;
	d->status  = 0;
	d->command = 0x01 | 0x02 | 0x08;    /* end of packet, insert FCS, report status */
	c->tx_next = (c->tx_next + 1) % TX_COUNT;
	wr(c, REG_TDT, (uint32_t)c->tx_next);
	irq_restore(flag);
	return 1;
}

static int e1000_receive(net_device_t* dev, void* buffer, int max) {
	e1000_t* c = (e1000_t*)dev->driver;
	rx_desc_t* d = &c->rx[c->rx_next];
	if (!(d->status & 1)) return 0;
	int length = d->length;
	int ok = (d->status & 2) && !d->errors && length <= max;
	if (ok) memcpy(buffer, c->rx_buffers + c->rx_next * BUFFER_SIZE, (size_t)length);
	d->status = 0;
	wr(c, REG_RDT, (uint32_t)c->rx_next);   /* hand this one back */
	c->rx_next = (c->rx_next + 1) % RX_COUNT;
	return ok ? length : -1;
}

static int e1000_link_up(net_device_t* dev) {
	e1000_t* c = (e1000_t*)dev->driver;
	return (rd(c, REG_STATUS) & 2) != 0;
}

static const struct { uint16_t id; const char* name; } k_models[] = {
	{ 0x100E, "Intel PRO/1000 MT Desktop (82540EM)" },
	{ 0x100F, "Intel PRO/1000 MT (82545EM)" },
	{ 0x1004, "Intel PRO/1000 T Server (82543GC)" },
	{ 0x1009, "Intel PRO/1000 F (82544EI)" },
	{ 0x100C, "Intel PRO/1000 T (82544GC)" },
	{ 0x1010, "Intel PRO/1000 MT Dual (82546EB)" },
	{ 0x1015, "Intel PRO/1000 MT Mobile (82540EM)" },
	{ 0x1019, "Intel PRO/1000 CT (82547EI)" },
	{ 0x101E, "Intel PRO/1000 MT Mobile (82540EP)" },
	{ 0x1026, "Intel PRO/1000 MT (82545GM)" },
	{ 0x1075, "Intel PRO/1000 GT (82547GI)" },
	{ 0x1076, "Intel PRO/1000 GT (82541GI)" },
	{ 0x107C, "Intel PRO/1000 GT (82541PI)" },
	{ 0x10D3, "Intel 82574L Gigabit" },
};

typedef struct { pci_device_t dev; const char* name; int found; } probe_t;

static int probe_visit(const pci_device_t* d, void* context) {
	probe_t* p = (probe_t*)context;
	if (d->vendor != 0x8086) return 0;
	for (unsigned i = 0; i < sizeof(k_models) / sizeof(k_models[0]); i++) {
		if (d->device == k_models[i].id) {
			p->dev = *d; p->name = k_models[i].name; p->found = 1;
			return 1;
		}
	}
	return 0;
}

int e1000_probe(void) {
	probe_t p;
	memset(&p, 0, sizeof(p));
	pci_scan(probe_visit, &p);
	if (!p.found) return 0;

	int is_io = 0;
	uint32_t base = pci_bar(&p.dev, 0, &is_io);
	if (!base || is_io) { debug_log("e1000: no register window\n"); return 0; }
	uint32_t size = pci_bar_size(&p.dev, 0);
	if (size < 0x20000) size = 0x20000;
	vm_map_mmio(base, size);
	pci_enable(&p.dev);

	e1000_t* c = &g_card;
	c->regs = (volatile uint8_t*)base;

	/* Reset, then link up with auto speed detection */
	wr(c, REG_IMC, 0xFFFFFFFFu);
	wr(c, REG_CTRL, rd(c, REG_CTRL) | CTRL_RST);
	for (volatile int i = 0; i < 200000; i++) { }
	for (int i = 0; i < 100000 && (rd(c, REG_CTRL) & CTRL_RST); i++) { }
	wr(c, REG_IMC, 0xFFFFFFFFu);
	(void)rd(c, REG_ICR);
	wr(c, REG_CTRL, (rd(c, REG_CTRL) | CTRL_SLU | CTRL_ASDE) & ~((1u << 3) | (1u << 31) | (1u << 7)));

	/* The address the card loaded from its EEPROM */
	uint32_t low = rd(c, REG_RAL), high = rd(c, REG_RAH);
	uint8_t* mac = g_dev.mac;
	if (low || (high & 0xFFFF)) {
		mac[0] = (uint8_t)low; mac[1] = (uint8_t)(low >> 8);
		mac[2] = (uint8_t)(low >> 16); mac[3] = (uint8_t)(low >> 24);
		mac[4] = (uint8_t)high; mac[5] = (uint8_t)(high >> 8);
	} else {
		for (int i = 0; i < 3; i++) {
			uint16_t w = eeprom_read(c, (uint8_t)i);
			mac[i * 2] = (uint8_t)w; mac[i * 2 + 1] = (uint8_t)(w >> 8);
		}
		wr(c, REG_RAL, (uint32_t)mac[0] | (uint32_t)mac[1] << 8 | (uint32_t)mac[2] << 16 | (uint32_t)mac[3] << 24);
	}
	wr(c, REG_RAH, (uint32_t)mac[4] | (uint32_t)mac[5] << 8 | (1u << 31));
	for (int i = 0; i < 128; i++) wr(c, REG_MTA + i * 4, 0);

	c->rx = (rx_desc_t*)dma_alloc(RX_COUNT * sizeof(rx_desc_t), 128);
	c->tx = (tx_desc_t*)dma_alloc(TX_COUNT * sizeof(tx_desc_t), 128);
	c->rx_buffers = (uint8_t*)dma_alloc(RX_COUNT * BUFFER_SIZE, 16);
	c->tx_buffers = (uint8_t*)dma_alloc(TX_COUNT * BUFFER_SIZE, 16);
	if (!c->rx || !c->tx || !c->rx_buffers || !c->tx_buffers) {
		debug_log("e1000: out of memory\n");
		return 0;
	}
	for (int i = 0; i < RX_COUNT; i++) c->rx[i].address = (uint32_t)(c->rx_buffers + i * BUFFER_SIZE);

	wr(c, REG_RDBAL, (uint32_t)c->rx);
	wr(c, REG_RDBAH, 0);
	wr(c, REG_RDLEN, RX_COUNT * sizeof(rx_desc_t));
	wr(c, REG_RDH, 0);
	wr(c, REG_RDT, RX_COUNT - 1);
	c->rx_next = 0;
	wr(c, REG_RCTL, RCTL_EN | RCTL_BAM | RCTL_SECRC);   /* 2 KiB buffers */

	wr(c, REG_TDBAL, (uint32_t)c->tx);
	wr(c, REG_TDBAH, 0);
	wr(c, REG_TDLEN, TX_COUNT * sizeof(tx_desc_t));
	wr(c, REG_TDH, 0);
	wr(c, REG_TDT, 0);
	c->tx_next = 0;
	wr(c, REG_TCTL, TCTL_EN | TCTL_PSP | (0x0Fu << 4) | (0x40u << 12));
	wr(c, REG_TIPG, 0x0060200Au);

	g_dev.name    = p.name;
	g_dev.send    = e1000_send;
	g_dev.receive = e1000_receive;
	g_dev.link_up = e1000_link_up;
	g_dev.driver  = c;
	debug_log("e1000: ");
	debug_log(p.name);
	debug_log(" ready\n");
	net_register(&g_dev);
	return 1;
}
