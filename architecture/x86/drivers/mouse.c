// SPDX-License-Identifier: GPL-2.0-only
#include <kernel/debug_log.h>
#include <kernel/mouse.h>
#include <kernel/input_output.h>
#include <kernel/framebuffer.h>
#include <kernel/interrupts.h>
#include <kernel/scheduler.h>

/*
 * PS/2 mouse on the controller's auxiliary port.
 *
 * IRQ 12 assembles the 3-byte packets and records pointer events in a
 * queue. Plain movement merges into the newest queued event; a change of
 * buttons always gets its own entry, so a quick click can never be lost
 * between two polls.
 */

static void mouse_wait(uint8_t type) {
	uint32_t timeout = 100000;
	if (type == 0) {
		while (timeout--) {
			if ((inb(0x64) & 1) == 1) return;
		}
	} else {
		while (timeout--) {
			if ((inb(0x64) & 2) == 0) return;
		}
	}
}

static void mouse_write(uint8_t val) {
	mouse_wait(1);
	outb(0x64, 0xD4);
	mouse_wait(1);
	outb(0x60, val);
}

/* A byte from the mouse; keyboard bytes that arrive meanwhile are
 * skipped. 0 if nothing came. */
static uint8_t mouse_read(void) {
	for (uint32_t timeout = 200000; timeout; timeout--) {
		uint8_t status = inb(0x64);
		if (!(status & 1)) continue;
		uint8_t data = inb(0x60);
		if (status & 0x20) return data;     /* from the auxiliary port */
	}
	return 0;
}

/* Sends a command and waits for its acknowledge (0xFA) */
static int mouse_command(uint8_t value) {
	for (int attempt = 0; attempt < 3; attempt++) {
		mouse_write(value);
		uint8_t answer = mouse_read();
		if (answer == 0xFA) return 1;
		if (answer != 0xFE) return 0;       /* 0xFE: resend */
	}
	return 0;
}

static void mouse_flush(void) {
	for (int i = 0; i < 32 && (inb(0x64) & 1); i++) (void)inb(0x60);
}

/* The sample-rate "knock" that unlocks a wheel; returns the new ID */
static uint8_t mouse_knock(uint8_t a, uint8_t b, uint8_t c) {
	const uint8_t rates[3] = { a, b, c };
	for (int i = 0; i < 3; i++) {
		if (!mouse_command(0xF3) || !mouse_command(rates[i])) return 0;
	}
	if (!mouse_command(0xF2)) return 0;    /* get device ID */
	return mouse_read();
}

#define QUEUE_SIZE 32

typedef struct { int x, y; uint8_t buttons; int8_t wheel; } pointer_event_t;

static volatile pointer_event_t g_queue[QUEUE_SIZE];
static volatile uint32_t g_head = 0, g_tail = 0;

static int g_mouse_pixel_x = 512;
static int g_mouse_pixel_y = 384;
static uint8_t g_mouse_buttons = 0;
static int g_initialized = 0;

static uint8_t mouse_cycle = 0;
static int8_t mouse_bytes[4];
static int    g_packet_size = 3;          /* 4 with a scroll wheel */

static void record_event(int wheel) {
	uint32_t newest = (g_head + QUEUE_SIZE - 1) % QUEUE_SIZE;
	if (!wheel && g_head != g_tail && g_queue[newest].buttons == g_mouse_buttons &&
	    g_queue[newest].wheel == 0) {
		g_queue[newest].x = g_mouse_pixel_x;          /* merge movement */
		g_queue[newest].y = g_mouse_pixel_y;
		return;
	}
	uint32_t next = (g_head + 1) % QUEUE_SIZE;
	if (next == g_tail) g_tail = (g_tail + 1) % QUEUE_SIZE;  /* drop oldest */
	g_queue[g_head].x = g_mouse_pixel_x;
	g_queue[g_head].y = g_mouse_pixel_y;
	g_queue[g_head].buttons = g_mouse_buttons;
	g_queue[g_head].wheel = (int8_t)wheel;
	g_head = next;
}

static void handle_byte(uint8_t data) {
	/* Alignment check: byte 0 of a packet always has bit 3 set */
	if (mouse_cycle == 0 && (data & 8) == 0) return;

	mouse_bytes[mouse_cycle++] = (int8_t)data;
	if (mouse_cycle < g_packet_size) return;
	mouse_cycle = 0;

	uint8_t flags = (uint8_t)mouse_bytes[0];
	if (flags & 0xC0) return;                      /* overflow: discard */

	int x_delta = (uint8_t)mouse_bytes[1];
	int y_delta = (uint8_t)mouse_bytes[2];
	if (flags & 0x10) x_delta |= ~0xFF;            /* sign extension */
	if (flags & 0x20) y_delta |= ~0xFF;

	g_mouse_buttons = flags & 7;
	g_mouse_pixel_x += x_delta;
	g_mouse_pixel_y -= y_delta;

	/* Clamp within the actual screen (VGA text fallback: 1024x768) */
	int max_x = fb_is_available() ? fb_get_width()  : 1024;
	int max_y = fb_is_available() ? fb_get_height() : 768;
	if (g_mouse_pixel_x < 0) g_mouse_pixel_x = 0;
	if (g_mouse_pixel_x >= max_x) g_mouse_pixel_x = max_x - 1;
	if (g_mouse_pixel_y < 0) g_mouse_pixel_y = 0;
	if (g_mouse_pixel_y >= max_y) g_mouse_pixel_y = max_y - 1;

	/* IntelliMouse: 4th byte holds the wheel movement (4-bit signed) */
	int wheel = 0;
	if (g_packet_size == 4) {
		wheel = mouse_bytes[3] & 0x0F;
		if (wheel & 0x08) wheel -= 16;
	}
	record_event(wheel);
}

static void clamp_position(void) {
	int max_x = fb_is_available() ? fb_get_width()  : 1024;
	int max_y = fb_is_available() ? fb_get_height() : 768;
	if (g_mouse_pixel_x < 0) g_mouse_pixel_x = 0;
	if (g_mouse_pixel_x >= max_x) g_mouse_pixel_x = max_x - 1;
	if (g_mouse_pixel_y < 0) g_mouse_pixel_y = 0;
	if (g_mouse_pixel_y >= max_y) g_mouse_pixel_y = max_y - 1;
}

/* USB mice: movement in pixels, y down */
void mouse_usb_relative(int dx, int dy, uint8_t buttons, int wheel) {
	int flag = irq_save();
	g_mouse_pixel_x += dx;
	g_mouse_pixel_y += dy;
	clamp_position();
	g_mouse_buttons = buttons & 7;
	record_event(wheel);
	irq_restore(flag);
	scheduler_notify_input();
}

/* USB tablets (virtual machines): a position within 0..range */
void mouse_usb_absolute(int x, int x_range, int y, int y_range, uint8_t buttons, int wheel) {
	int max_x = fb_is_available() ? fb_get_width()  : 1024;
	int max_y = fb_is_available() ? fb_get_height() : 768;
	if (x_range <= 0 || y_range <= 0) return;
	int flag = irq_save();
	g_mouse_pixel_x = (int)((uint32_t)x * (uint32_t)(max_x - 1) / (uint32_t)x_range);
	g_mouse_pixel_y = (int)((uint32_t)y * (uint32_t)(max_y - 1) / (uint32_t)y_range);
	clamp_position();
	g_mouse_buttons = buttons & 7;
	record_event(wheel);
	irq_restore(flag);
	scheduler_notify_input();
}

static void mouse_irq(void) {
	while ((inb(0x64) & 0x21) == 0x21) {
		handle_byte(inb(0x60));
	}
	scheduler_notify_input();
}

void mouse_init(void) {
	if (g_initialized) return;
	uint8_t status;

	/* Start centred on whatever screen we actually got */
	if (fb_is_available()) {
		g_mouse_pixel_x = fb_get_width()  / 2;
		g_mouse_pixel_y = fb_get_height() / 2;
	}

	int flag = irq_save();

	// 1. Enable auxiliary mouse device
	mouse_wait(1);
	outb(0x64, 0xA8);

	// 2. Enable keyboard and mouse interrupts in the controller configuration
	mouse_wait(1);
	outb(0x64, 0x20);
	mouse_wait(0);
	status = inb(0x60) | 3;     /* bit 0: IRQ1, bit 1: IRQ12 */
	status &= ~0x20;            /* make sure the mouse clock is on */

	mouse_wait(1);
	outb(0x64, 0x60);
	mouse_wait(1);
	outb(0x60, status);

	// 3. Set mouse default values
	mouse_flush();
	mouse_command(0xF6);

	// 4. Ask for the scroll wheel. The IntelliMouse "knock" (sample rates
	//    200, 100, 80) makes a wheel mouse report ID 3; the Explorer knock
	//    (200, 200, 80) after it gives ID 4. Both then send 4-byte packets
	//    with the wheel in the low four bits of the last byte.
	uint8_t id = mouse_knock(200, 100, 80);
	if (id == 3) {
		uint8_t ex = mouse_knock(200, 200, 80);
		if (ex == 4) id = 4;
	}
	if (id == 3 || id == 4) g_packet_size = 4;
	mouse_command(0xF3);                      /* back to a normal rate */
	mouse_command(100);
	debug_log("mouse: id ");
	debug_log_decimal(id);
	debug_log(g_packet_size == 4 ? ", scroll wheel\n" : ", no scroll wheel\n");

	// 5. Enable data reporting
	mouse_command(0xF4);

	g_initialized = 1;
	irq_install(12, mouse_irq);
	irq_restore(flag);
}

void mouse_discard_pending(void) {
	int flag = irq_save();
	g_tail = g_head;
	irq_restore(flag);
}

bool mouse_poll(MouseState* state) {
	int flag = irq_save();
	if (!g_initialized) {
		/* Interrupts not set up yet: read the controller directly */
		uint8_t status = inb(0x64);
		if ((status & 0x21) == 0x21) handle_byte(inb(0x60));
	}
	bool got = false;
	if (g_tail != g_head) {
		pointer_event_t e = g_queue[g_tail];
		g_tail = (g_tail + 1) % QUEUE_SIZE;
		state->x       = e.x / 8;       /* character cells (8x16) */
		state->y       = e.y / 16;
		state->pixel_x = e.x;
		state->pixel_y = e.y;
		state->buttons = e.buttons;
		state->wheel   = e.wheel;
		got = true;
	}
	irq_restore(flag);
	return got;
}
