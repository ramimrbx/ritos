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

static uint8_t mouse_read(void) {
	mouse_wait(0);
	return inb(0x60);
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
	mouse_write(0xF6);
	mouse_read(); // ACK

	// 4. Ask for the scroll wheel: the IntelliMouse "knock" is setting the
	//    sample rate to 200, 100, 80; the mouse then reports ID 3
	static const uint8_t knock[3] = { 200, 100, 80 };
	for (int i = 0; i < 3; i++) {
		mouse_write(0xF3); mouse_read();
		mouse_write(knock[i]); mouse_read();
	}
	mouse_write(0xF2); mouse_read();          /* get ID (ACK, then ID) */
	if (mouse_read() == 3) g_packet_size = 4;

	// 5. Enable data reporting
	mouse_write(0xF4);
	mouse_read(); // ACK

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
