// SPDX-License-Identifier: GPL-2.0-only
/*
 * xHCI (USB 3) host controller driver.
 *
 * xHCI runs every USB speed (1.1 keyboards to USB 3 drives) through one
 * controller, which is what PCs have had for a decade and what QEMU
 * (qemu-xhci) and VirtualBox (USB 3.0 controller) offer.
 *
 * The controller works from rings of 16-byte TRBs in memory: a command
 * ring, one transfer ring per endpoint, and an event ring where it reports
 * what finished. This driver polls the event ring instead of taking
 * interrupts. Device contexts tell the controller about each device and
 * its endpoints.
 */
#include "usb_internal.h"
#include <kernel/memory.h>
#include <kernel/string.h>
#include <kernel/debug_log.h>
#include <kernel/virtual_memory.h>
#include <kernel/interrupts.h>
#include <kernel/scheduler.h>

/* ── Registers ────────────────────────────────────────────────────────── */

#define CAP_LENGTH      0x00
#define CAP_HCSPARAMS1  0x04
#define CAP_HCSPARAMS2  0x08
#define CAP_HCCPARAMS1  0x10
#define CAP_DBOFF       0x14
#define CAP_RTSOFF      0x18

#define OP_USBCMD       0x00
#define OP_USBSTS       0x04
#define OP_CRCR         0x18
#define OP_DCBAAP       0x30
#define OP_CONFIG       0x38
#define OP_PORTSC(n)    (0x400 + 0x10 * ((n) - 1))

#define CMD_RUN         (1u << 0)
#define CMD_RESET       (1u << 1)
#define STS_HALTED      (1u << 0)
#define STS_NOT_READY   (1u << 11)

#define PORT_CCS        (1u << 0)
#define PORT_PED        (1u << 1)
#define PORT_PR         (1u << 4)
#define PORT_PP         (1u << 9)
#define PORT_CSC        (1u << 17)
#define PORT_PRC        (1u << 21)
#define PORT_CHANGES    0x00FE0000u     /* write-1-to-clear change bits */

#define IR_IMAN         0x00
#define IR_ERSTSZ       0x08
#define IR_ERSTBA       0x10
#define IR_ERDP         0x18

/* TRB types */
#define TRB_NORMAL          1
#define TRB_SETUP           2
#define TRB_DATA            3
#define TRB_STATUS          4
#define TRB_LINK            6
#define TRB_ENABLE_SLOT     9
#define TRB_DISABLE_SLOT    10
#define TRB_ADDRESS_DEVICE  11
#define TRB_CONFIGURE_EP    12
#define TRB_EVALUATE        13
#define TRB_RESET_EP        14
#define TRB_SET_DEQUEUE     16
#define TRB_TRANSFER_EVENT  32
#define TRB_COMMAND_DONE    33
#define TRB_PORT_CHANGE     34

#define TRB_CYCLE   (1u << 0)
#define TRB_TOGGLE  (1u << 1)
#define TRB_ISP     (1u << 2)
#define TRB_IOC     (1u << 5)
#define TRB_IDT     (1u << 6)
#define TRB_DIR_IN  (1u << 16)

#define CODE_SUCCESS 1
#define CODE_STALL   6
#define CODE_SHORT   13

typedef struct {
	volatile uint32_t parameter_low, parameter_high, status, control;
} trb_t;

#define RING_SIZE   64
#define EVENT_SIZE  256
#define MAX_SLOTS   32

typedef struct {
	trb_t* trbs;
	int    index;
	uint32_t cycle;
} ring_t;

typedef struct {
	int      used;
	ring_t   ring;
	int      type;
	/* completion of the last transfer queued with IOC */
	volatile int      done;
	volatile int      code;
	volatile uint32_t residual;
	volatile uint32_t short_residual;
	uint32_t waiting_for;            /* address of the TRB that ends it */
	int      length;
} endpoint_t;

typedef struct {
	int        used;
	int        port, speed;
	uint8_t*   output;               /* device context */
	uint8_t*   input;                /* input context */
	endpoint_t endpoints[32];        /* by DCI */
	int        last_dci;
} slot_t;

static volatile uint8_t* g_cap;
static volatile uint8_t* g_op;
static volatile uint8_t* g_rt;
static volatile uint32_t* g_doorbells;
static int       g_ports;
static int       g_max_slots;
static int       g_ctx;                /* context size: 32 or 64 bytes */
static uint64_t* g_dcbaa;
static ring_t    g_command;
static trb_t*    g_events;
static int       g_event_index;
static uint32_t  g_event_cycle;
static slot_t    g_slots[MAX_SLOTS + 1];
static int       g_port_changed[256];

/* last command completion */
static volatile int      g_command_done;
static volatile int      g_command_code;
static volatile int      g_command_slot;
static uint32_t          g_command_waiting;

static inline uint32_t r32(volatile uint8_t* base, uint32_t off) { return *(volatile uint32_t*)(base + off); }
static inline void w32(volatile uint8_t* base, uint32_t off, uint32_t v) { *(volatile uint32_t*)(base + off) = v; }
static inline void w64(volatile uint8_t* base, uint32_t off, uint64_t v) {
	w32(base, off, (uint32_t)v);
	w32(base, off + 4, (uint32_t)(v >> 32));
}
static inline void barrier(void) { __asm__ volatile("" ::: "memory"); }

static void delay_ms(uint32_t ms) {
	uint32_t start = timer_milliseconds();
	while (timer_milliseconds() - start < ms) scheduler_yield();
}

void* usb_dma_alloc(uint32_t size, uint32_t align) {
	if (align < 64) align = 64;
	uint8_t* raw = (uint8_t*)kmalloc(size + align);
	if (!raw) return 0;
	uint32_t a = ((uint32_t)raw + align - 1) & ~(align - 1);
	memset((void*)a, 0, size);
	return (void*)a;
}

/* ── Rings ────────────────────────────────────────────────────────────── */

static int ring_init(ring_t* r) {
	/* 4 KiB aligned: a ring must not cross a 64 KiB boundary */
	r->trbs = (trb_t*)usb_dma_alloc(RING_SIZE * sizeof(trb_t), 4096);
	if (!r->trbs) return 0;
	r->index = 0;
	r->cycle = 1;
	trb_t* link = &r->trbs[RING_SIZE - 1];
	link->parameter_low = (uint32_t)r->trbs;
	link->parameter_high = 0;
	link->status = 0;
	link->control = (TRB_LINK << 10) | TRB_TOGGLE;
	return 1;
}

/* Put a TRB on the ring; returns its address (what events point at) */
static uint32_t ring_push(ring_t* r, uint32_t low, uint32_t high, uint32_t status, uint32_t control) {
	trb_t* t = &r->trbs[r->index];
	t->parameter_low = low;
	t->parameter_high = high;
	t->status = status;
	barrier();
	t->control = (control & ~TRB_CYCLE) | r->cycle;
	uint32_t address = (uint32_t)t;
	if (++r->index == RING_SIZE - 1) {
		trb_t* link = &r->trbs[RING_SIZE - 1];
		barrier();
		link->control = (TRB_LINK << 10) | TRB_TOGGLE | r->cycle;
		r->index = 0;
		r->cycle ^= 1;
	}
	return address;
}

/* ── Events ───────────────────────────────────────────────────────────── */

void xhci_process_events(void) {
	if (!g_events) return;
	int handled = 0;
	for (;;) {
		trb_t* e = &g_events[g_event_index];
		uint32_t control = e->control;
		if ((control & TRB_CYCLE) != g_event_cycle) break;
		uint32_t type = (control >> 10) & 63;
		uint32_t code = e->status >> 24;
		uint32_t pointer = e->parameter_low;
		if (type == TRB_COMMAND_DONE) {
			if (pointer == g_command_waiting) {
				g_command_code = (int)code;
				g_command_slot = (int)(control >> 24);
				g_command_done = 1;
			}
		} else if (type == TRB_TRANSFER_EVENT) {
			int slot = (int)(control >> 24), dci = (int)((control >> 16) & 31);
			if (slot > 0 && slot <= MAX_SLOTS && g_slots[slot].used) {
				endpoint_t* ep = &g_slots[slot].endpoints[dci];
				if (pointer == ep->waiting_for || (code != CODE_SUCCESS && code != CODE_SHORT)) {
					ep->code = (int)code;
					ep->residual = e->status & 0xFFFFFF;
					ep->done = 1;
				} else if (code == CODE_SHORT) {
					ep->short_residual = e->status & 0xFFFFFF;
				}
			}
		} else if (type == TRB_PORT_CHANGE) {
			int port = (int)(pointer >> 24);
			if (port > 0 && port < 256) g_port_changed[port] = 1;
		}
		handled++;
		if (++g_event_index == EVENT_SIZE) { g_event_index = 0; g_event_cycle ^= 1; }
	}
	if (handled) {
		volatile uint8_t* ir = g_rt + 0x20;
		w64(ir, IR_ERDP, (uint64_t)(uint32_t)&g_events[g_event_index] | 8u);
	}
}

static int run_command(uint32_t low, uint32_t status, uint32_t control, int timeout_ms) {
	g_command_done = 0;
	g_command_waiting = ring_push(&g_command, low, 0, status, control);
	g_doorbells[0] = 0;
	uint32_t start = timer_milliseconds();
	while (!g_command_done) {
		xhci_process_events();
		if (g_command_done) break;
		if ((int)(timer_milliseconds() - start) > timeout_ms) {
			debug_log("xhci: command timed out\n");
			return -1;
		}
		scheduler_yield();
	}
	return g_command_code;
}

/* ── Controller start ─────────────────────────────────────────────────── */

static void take_from_bios(void) {
	uint32_t params = r32(g_cap, CAP_HCCPARAMS1);
	uint32_t offset = (params >> 16) * 4;
	while (offset) {
		volatile uint8_t* cap = g_cap + offset;
		uint32_t v = r32(cap, 0);
		if ((v & 0xFF) == 1) {
			/* USB legacy support: ask the firmware to let go */
			w32(cap, 0, v | (1u << 24));
			uint32_t start = timer_milliseconds();
			while ((r32(cap, 0) & (1u << 16)) && timer_milliseconds() - start < 1000) { }
			uint32_t control = r32(cap, 4);
			w32(cap, 4, (control & ~0x0000E011u) | 0xE0000000u);   /* no SMIs */
			break;
		}
		uint32_t next = (v >> 8) & 0xFF;
		offset = next ? offset + next * 4 : 0;
	}
}

int xhci_start(const pci_device_t* pci) {
	uint32_t base = pci_bar(pci, 0, 0);
	if (!base) { debug_log("xhci: registers above 4 GiB, not supported\n"); return 0; }
	uint32_t size = pci_bar_size(pci, 0);
	if (size < 0x10000) size = 0x10000;
	vm_map_mmio(base, size);
	pci_enable(pci);

	/* Intel chipsets: send every port to xHCI rather than EHCI */
	if (pci->vendor == 0x8086) {
		pci_write32(pci, 0xD8, pci_read32(pci, 0xDC));
		pci_write32(pci, 0xD0, pci_read32(pci, 0xD4));
	}

	g_cap = (volatile uint8_t*)base;
	g_op = g_cap + (r32(g_cap, CAP_LENGTH) & 0xFF);
	g_rt = g_cap + (r32(g_cap, CAP_RTSOFF) & ~31u);
	g_doorbells = (volatile uint32_t*)(g_cap + (r32(g_cap, CAP_DBOFF) & ~3u));
	uint32_t p1 = r32(g_cap, CAP_HCSPARAMS1);
	g_ports = (int)(p1 >> 24);
	g_max_slots = (int)(p1 & 0xFF);
	if (g_max_slots > MAX_SLOTS) g_max_slots = MAX_SLOTS;
	g_ctx = (r32(g_cap, CAP_HCCPARAMS1) & 4) ? 64 : 32;

	take_from_bios();

	/* Stop and reset */
	w32(g_op, OP_USBCMD, r32(g_op, OP_USBCMD) & ~CMD_RUN);
	uint32_t start = timer_milliseconds();
	while (!(r32(g_op, OP_USBSTS) & STS_HALTED) && timer_milliseconds() - start < 200) { }
	w32(g_op, OP_USBCMD, CMD_RESET);
	start = timer_milliseconds();
	while ((r32(g_op, OP_USBCMD) & CMD_RESET) || (r32(g_op, OP_USBSTS) & STS_NOT_READY)) {
		if (timer_milliseconds() - start > 1000) { debug_log("xhci: reset failed\n"); return 0; }
	}

	w32(g_op, OP_CONFIG, (uint32_t)g_max_slots);
	g_dcbaa = (uint64_t*)usb_dma_alloc((uint32_t)(g_max_slots + 1) * 8, 64);
	if (!g_dcbaa) return 0;

	/* Scratchpad pages the controller asked for */
	uint32_t p2 = r32(g_cap, CAP_HCSPARAMS2);
	int scratch = (int)(((p2 >> 21) & 0x1F) << 5 | ((p2 >> 27) & 0x1F));
	if (scratch) {
		uint64_t* list = (uint64_t*)usb_dma_alloc((uint32_t)scratch * 8, 64);
		if (!list) return 0;
		for (int i = 0; i < scratch; i++) {
			void* page = usb_dma_alloc(4096, 4096);
			if (!page) return 0;
			list[i] = (uint32_t)page;
		}
		g_dcbaa[0] = (uint32_t)list;
	}
	w64(g_op, OP_DCBAAP, (uint32_t)g_dcbaa);

	if (!ring_init(&g_command)) return 0;
	w64(g_op, OP_CRCR, (uint32_t)g_command.trbs | 1u);

	g_events = (trb_t*)usb_dma_alloc(EVENT_SIZE * sizeof(trb_t), 4096);
	uint32_t* erst = (uint32_t*)usb_dma_alloc(16, 64);
	if (!g_events || !erst) return 0;
	erst[0] = (uint32_t)g_events; erst[1] = 0; erst[2] = EVENT_SIZE; erst[3] = 0;
	g_event_index = 0;
	g_event_cycle = 1;
	volatile uint8_t* ir = g_rt + 0x20;
	w32(ir, IR_IMAN, 0);                 /* polled: no interrupts */
	w32(ir, IR_ERSTSZ, 1);
	w64(ir, IR_ERDP, (uint32_t)g_events);
	w64(ir, IR_ERSTBA, (uint32_t)erst);

	w32(g_op, OP_USBCMD, CMD_RUN);
	start = timer_milliseconds();
	while (r32(g_op, OP_USBSTS) & STS_HALTED) {
		if (timer_milliseconds() - start > 500) { debug_log("xhci: does not start\n"); return 0; }
	}
	/* Power the ports */
	for (int p = 1; p <= g_ports; p++) {
		uint32_t sc = r32(g_op, OP_PORTSC(p));
		if (!(sc & PORT_PP)) w32(g_op, OP_PORTSC(p), (sc & ~(PORT_PED | PORT_CHANGES)) | PORT_PP);
		g_port_changed[p] = 1;          /* look at every port once */
	}
	debug_log("xhci: running, ");
	debug_log_decimal((uint32_t)g_ports);
	debug_log(" ports\n");
	return 1;
}

int xhci_port_count(void) { return g_ports; }

int xhci_port_status(int port, int* changed) {
	uint32_t sc = r32(g_op, OP_PORTSC(port));
	int change = g_port_changed[port] || (sc & PORT_CSC);
	g_port_changed[port] = 0;
	if (sc & PORT_CHANGES) w32(g_op, OP_PORTSC(port), (sc & ~PORT_PED) & ~PORT_PR);
	if (changed) *changed = change;
	return (sc & PORT_CCS) ? 1 : 0;
}

int xhci_port_enable(int port) {
	uint32_t sc = r32(g_op, OP_PORTSC(port));
	if (!(sc & PORT_CCS)) return 0;
	if (!(sc & PORT_PED)) {
		/* USB 2 ports need a reset to enable; USB 3 ports train by themselves */
		w32(g_op, OP_PORTSC(port), (sc & ~(PORT_PED | PORT_CHANGES)) | PORT_PR);
		uint32_t start = timer_milliseconds();
		for (;;) {
			sc = r32(g_op, OP_PORTSC(port));
			if (!(sc & PORT_PR) && (sc & PORT_PED)) break;
			if (timer_milliseconds() - start > 500) return 0;
			scheduler_yield();
		}
		w32(g_op, OP_PORTSC(port), (sc & ~PORT_PED) | PORT_PRC | PORT_CSC);
		delay_ms(20);
	}
	sc = r32(g_op, OP_PORTSC(port));
	if (!(sc & PORT_PED)) return 0;
	int speed = (int)((sc >> 10) & 15);
	return speed ? speed : USB_SPEED_FULL;
}

/* ── Contexts ─────────────────────────────────────────────────────────── */

static uint32_t* input_control(slot_t* s) { return (uint32_t*)s->input; }
static uint32_t* input_slot(slot_t* s)    { return (uint32_t*)(s->input + g_ctx); }
static uint32_t* input_ep(slot_t* s, int dci) { return (uint32_t*)(s->input + g_ctx * (dci + 1)); }

static int default_max_packet(int speed) {
	switch (speed) {
	case USB_SPEED_LOW:   return 8;
	case USB_SPEED_FULL:  return 8;
	case USB_SPEED_HIGH:  return 64;
	default:              return 512;
	}
}

int xhci_slot_create(int port, int speed) {
	if (run_command(0, 0, TRB_ENABLE_SLOT << 10, 1000) != CODE_SUCCESS) return 0;
	int id = g_command_slot;
	if (id <= 0 || id > g_max_slots) return 0;
	slot_t* s = &g_slots[id];
	memset(s, 0, sizeof(*s));
	s->output = (uint8_t*)usb_dma_alloc((uint32_t)g_ctx * 32, 64);
	s->input = (uint8_t*)usb_dma_alloc((uint32_t)g_ctx * 33, 64);
	endpoint_t* ep0 = &s->endpoints[1];
	if (!s->output || !s->input || !ring_init(&ep0->ring)) return 0;
	s->used = 1;
	s->port = port;
	s->speed = speed;
	s->last_dci = 1;
	ep0->used = 1;
	ep0->type = USB_TRANSFER_CONTROL;
	g_dcbaa[id] = (uint32_t)s->output;

	input_control(s)[1] = 3;                         /* add slot and EP0 */
	uint32_t* sc = input_slot(s);
	sc[0] = ((uint32_t)speed << 20) | (1u << 27);    /* one context entry */
	sc[1] = (uint32_t)port << 16;
	uint32_t* ec = input_ep(s, 1);
	ec[1] = (3u << 1) | (4u << 3) | ((uint32_t)default_max_packet(speed) << 16);
	ec[2] = (uint32_t)ep0->ring.trbs | 1u;
	ec[3] = 0;
	ec[4] = 8;
	if (run_command((uint32_t)s->input, 0, (TRB_ADDRESS_DEVICE << 10) | ((uint32_t)id << 24), 2000) != CODE_SUCCESS) {
		debug_log("xhci: address device failed\n");
		xhci_slot_destroy(id);
		return 0;
	}
	delay_ms(2);
	return id;
}

void xhci_slot_destroy(int id) {
	if (id <= 0 || id > MAX_SLOTS) return;
	run_command(0, 0, (TRB_DISABLE_SLOT << 10) | ((uint32_t)id << 24), 1000);
	g_dcbaa[id] = 0;
	/* (the rings and contexts stay allocated: they are small and the
	 * controller may still read them for a moment) */
	g_slots[id].used = 0;
}

int xhci_set_max_packet0(int id, int max_packet) {
	slot_t* s = &g_slots[id];
	memset(s->input, 0, (size_t)g_ctx * 2);
	input_control(s)[1] = 2;                         /* EP0 only */
	uint32_t* ec = input_ep(s, 1);
	ec[1] = (ec[1] & 0xFFFF) | ((uint32_t)max_packet << 16);
	return run_command((uint32_t)s->input, 0, (TRB_EVALUATE << 10) | ((uint32_t)id << 24), 1000) == CODE_SUCCESS;
}

/* ── Transfers ────────────────────────────────────────────────────────── */

static int wait_endpoint(endpoint_t* ep, int timeout_ms) {
	uint32_t start = timer_milliseconds();
	while (!ep->done) {
		xhci_process_events();
		if (ep->done) break;
		if ((int)(timer_milliseconds() - start) > timeout_ms) return 0;
		scheduler_yield();
	}
	return 1;
}

static uint8_t* g_bounce;          /* control transfers: one page */

int xhci_control(int id, uint8_t request_type, uint8_t request, uint16_t value,
                 uint16_t index, uint16_t length, void* data) {
	slot_t* s = &g_slots[id];
	if (!s->used || length > 4096) return -1;
	if (!g_bounce && !(g_bounce = (uint8_t*)usb_dma_alloc(4096, 4096))) return -1;
	endpoint_t* ep = &s->endpoints[1];
	int in = (request_type & 0x80) != 0;
	if (!in && length) memcpy(g_bounce, data, length);

	uint32_t setup_low = (uint32_t)request_type | ((uint32_t)request << 8) | ((uint32_t)value << 16);
	uint32_t setup_high = (uint32_t)index | ((uint32_t)length << 16);
	uint32_t transfer_type = length ? (in ? 3u : 2u) : 0u;
	ep->done = 0;
	ep->short_residual = 0;
	ring_push(&ep->ring, setup_low, setup_high, 8, (TRB_SETUP << 10) | TRB_IDT | (transfer_type << 16));
	if (length)
		ring_push(&ep->ring, (uint32_t)g_bounce, 0, length,
		          (TRB_DATA << 10) | (in ? (TRB_DIR_IN | TRB_ISP) : 0));
	ep->waiting_for = ring_push(&ep->ring, 0, 0, 0,
	                            (TRB_STATUS << 10) | TRB_IOC | ((length && in) ? 0 : TRB_DIR_IN));
	g_doorbells[id] = 1;
	if (!wait_endpoint(ep, 2000)) return -1;
	if (ep->code != CODE_SUCCESS && ep->code != CODE_SHORT) {
		if (ep->code == CODE_STALL) {
			/* A stalled control endpoint recovers by itself on the next
			 * setup, but the ring has to be restarted */
			xhci_endpoint_reset(id, 0);
		}
		return -1;
	}
	int got = length - (int)ep->short_residual;
	if (got < 0) got = 0;
	if (in && got) memcpy(data, g_bounce, (size_t)got);
	return got;
}

static int dci_of(uint8_t address) {
	int number = address & 15;
	if (number == 0) return 1;
	return number * 2 + ((address & 0x80) ? 1 : 0);
}

int xhci_endpoint_add(int id, uint8_t address, int type, int max_packet, int interval) {
	slot_t* s = &g_slots[id];
	int dci = dci_of(address);
	endpoint_t* ep = &s->endpoints[dci];
	if (!ep->ring.trbs && !ring_init(&ep->ring)) return 0;
	ep->ring.index = 0;
	ep->ring.cycle = 1;
	for (int i = 0; i < RING_SIZE - 1; i++) ep->ring.trbs[i].control = 0;
	ep->ring.trbs[RING_SIZE - 1].control = (TRB_LINK << 10) | TRB_TOGGLE;
	ep->used = 1;
	ep->type = type;
	if (dci > s->last_dci) s->last_dci = dci;

	memset(s->input, 0, (size_t)g_ctx * 33);
	input_control(s)[1] = 1u | (1u << dci);
	/* Slot context: as the controller has it, with more entries */
	memcpy(input_slot(s), s->output, (size_t)g_ctx);
	uint32_t* sc = input_slot(s);
	sc[0] = (sc[0] & ~(31u << 27)) | ((uint32_t)s->last_dci << 27);
	sc[3] = 0;

	int in = (address & 0x80) != 0;
	uint32_t ep_type = type == USB_TRANSFER_BULK ? (in ? 6u : 2u) : (in ? 7u : 3u);
	int iv = 0;
	if (type == USB_TRANSFER_INTERRUPT) {
		if (s->speed == USB_SPEED_FULL || s->speed == USB_SPEED_LOW) {
			int frames = interval > 0 ? interval * 8 : 8;
			while ((1 << (iv + 1)) <= frames) iv++;
			if (iv < 3) iv = 3;
			if (iv > 10) iv = 10;
		} else {
			iv = interval > 0 ? interval - 1 : 0;
			if (iv > 15) iv = 15;
		}
	}
	uint32_t* ec = input_ep(s, dci);
	ec[0] = (uint32_t)iv << 16;
	ec[1] = (3u << 1) | (ep_type << 3) | ((uint32_t)max_packet << 16);
	ec[2] = (uint32_t)ep->ring.trbs | 1u;
	ec[3] = 0;
	ec[4] = type == USB_TRANSFER_INTERRUPT
	        ? ((uint32_t)max_packet | ((uint32_t)max_packet << 16))
	        : 3072u;
	int code = run_command((uint32_t)s->input, 0, (TRB_CONFIGURE_EP << 10) | ((uint32_t)id << 24), 1000);
	if (code != CODE_SUCCESS) {
		debug_log("xhci: configure endpoint failed\n");
		return 0;
	}
	return 1;
}

int xhci_submit(int id, uint8_t address, void* data, int length) {
	slot_t* s = &g_slots[id];
	int dci = dci_of(address);
	endpoint_t* ep = &s->endpoints[dci];
	if (!s->used || !ep->used || length <= 0 || length > 65536) return 0;
	ep->done = 0;
	ep->short_residual = 0;
	ep->length = length;
	ep->waiting_for = ring_push(&ep->ring, (uint32_t)data, 0, (uint32_t)length,
	                            (TRB_NORMAL << 10) | TRB_IOC | TRB_ISP);
	g_doorbells[id] = (uint32_t)dci;
	return 1;
}

int xhci_poll(int id, uint8_t address) {
	slot_t* s = &g_slots[id];
	endpoint_t* ep = &s->endpoints[dci_of(address)];
	if (!s->used || !ep->used) return -2;
	if (!ep->done) return -1;
	if (ep->code != CODE_SUCCESS && ep->code != CODE_SHORT) return ep->code == CODE_STALL ? -3 : -2;
	int got = ep->length - (int)ep->residual;
	return got < 0 ? 0 : got;
}

int xhci_transfer(int id, uint8_t address, void* data, int length, int timeout_ms) {
	if (!xhci_submit(id, address, data, length)) return -1;
	endpoint_t* ep = &g_slots[id].endpoints[dci_of(address)];
	if (!wait_endpoint(ep, timeout_ms)) return -1;
	int got = xhci_poll(id, address);
	if (got == -3) return -2;
	return got < 0 ? -1 : got;
}

int xhci_endpoint_reset(int id, uint8_t address) {
	slot_t* s = &g_slots[id];
	int dci = dci_of(address);
	endpoint_t* ep = &s->endpoints[dci];
	run_command(0, 0, (TRB_RESET_EP << 10) | ((uint32_t)dci << 16) | ((uint32_t)id << 24), 1000);
	/* Continue after the last TRB we queued */
	uint32_t dequeue = (uint32_t)&ep->ring.trbs[ep->ring.index] | ep->ring.cycle;
	run_command(dequeue, 0, (TRB_SET_DEQUEUE << 10) | ((uint32_t)dci << 16) | ((uint32_t)id << 24), 1000);
	return 1;
}
