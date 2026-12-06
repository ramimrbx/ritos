// SPDX-License-Identifier: GPL-2.0-only
#include <kernel/keyboard.h>
#include <kernel/input_output.h>
#include <kernel/interrupts.h>
#include <kernel/scheduler.h>

/*
 * PS/2 keyboard (scan code set 1, as translated by the controller).
 *
 * IRQ 1 reads every scan code the moment it arrives and turns key presses
 * into characters in a small queue, so nothing is lost while a program is
 * busy. keyboard_poll() takes characters out of that queue.
 */

/* Arrow keys keep the codes programs already use: 0x1E up, 0x1F down,
 * 0x1C left, 0x1D right. */
static const char g_normal[128] = {
    0,  27, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b',
  '\t', 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n',
    0,  'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`',   0,
  '\\', 'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/',   0,   '*',   0,
   ' ',   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
     0,   0, 0x1E,   0,   0, 0x1C,   0, 0x1D,   0,   0, 0x1F,   0,   0,   0
};

static const char g_shifted[128] = {
    0,  27, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b',
  '\t', 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n',
    0,  'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~',   0,
   '|', 'Z', 'X', 'C', 'V', 'B', 'N', 'M', '<', '>', '?',   0,   '*',   0,
   ' ',   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
     0,   0, 0x1E,   0,   0, 0x1C,   0, 0x1D,   0,   0, 0x1F,   0,   0,   0
};

#define SC_LEFT_SHIFT  0x2A
#define SC_RIGHT_SHIFT 0x36
#define SC_CAPS_LOCK   0x3A
#define SC_EXTENDED    0xE0
#define SC_CONTROL     0x1D

/* Key codes beyond plain characters (see RITOS_KEY_* in the SDK) */
#define KEY_HOME       0x0E
#define KEY_END        0x0F
#define KEY_PAGE_UP    0x10
#define KEY_PAGE_DOWN  0x11
#define KEY_DELETE     0x7F
#define KEY_CTRL_BASE  0x80        /* Ctrl+A = 0x81 ... Ctrl+Z = 0x9A */
#define KEY_SUPER      0x12        /* the Windows / Super key            */
#define KEY_SHIFT_FLAG 0x1000      /* Shift held with a navigation key   */
#define SC_LEFT_SUPER  0x5B        /* after E0                           */
#define SC_RIGHT_SUPER 0x5C

#define QUEUE_SIZE 64

static volatile uint16_t g_queue[QUEUE_SIZE];
static volatile uint32_t g_head = 0, g_tail = 0;
static int g_shift = 0, g_caps = 0, g_extended = 0, g_control = 0;
static int g_super_down = 0, g_super_alone = 0;
static int g_installed = 0;

static void queue_push(uint16_t key) {
	uint32_t next = (g_head + 1) % QUEUE_SIZE;
	if (next == g_tail) return;            /* full: drop */
	g_queue[g_head] = key;
	g_head = next;
	g_super_alone = 0;                     /* Super was part of a combination */
}

/* Navigation keys carry the Shift flag, for selecting text */
static void push_navigation(uint16_t key) {
	queue_push((uint16_t)(g_shift ? (key | KEY_SHIFT_FLAG) : key));
}

static void handle_scancode(uint8_t sc) {
	if (sc == SC_EXTENDED) { g_extended = 1; return; }
	int released = sc & 0x80;
	uint8_t code = sc & 0x7F;
	int extended = g_extended;
	g_extended = 0;

	if (code == SC_LEFT_SHIFT || code == SC_RIGHT_SHIFT) {
		if (!extended) g_shift = !released;   /* E0 2A is a fake shift */
		return;
	}
	if (code == SC_CONTROL) { g_control = !released; return; }
	/* Super opens the start menu when it is released on its own */
	if (extended && (code == SC_LEFT_SUPER || code == SC_RIGHT_SUPER)) {
		if (!released) {
			if (!g_super_down) { g_super_down = 1; g_super_alone = 1; }
		} else {
			if (g_super_down && g_super_alone) {
				queue_push(KEY_SUPER);
			}
			g_super_down = 0;
			g_super_alone = 0;
		}
		return;
	}
	if (released) return;
	if (code == SC_CAPS_LOCK) { g_caps = !g_caps; return; }

	/* Navigation keys (also the keypad with Num Lock off) */
	switch (code) {
	case 0x47: push_navigation(KEY_HOME); return;
	case 0x4F: push_navigation(KEY_END); return;
	case 0x49: push_navigation(KEY_PAGE_UP); return;
	case 0x51: push_navigation(KEY_PAGE_DOWN); return;
	case 0x53: queue_push(KEY_DELETE); return;
	case 0x4B: push_navigation(0x1C); return;      /* left  */
	case 0x4D: push_navigation(0x1D); return;      /* right */
	case 0x48: push_navigation(0x1E); return;      /* up    */
	case 0x50: push_navigation(0x1F); return;      /* down  */
	}

	char c = g_shift ? g_shifted[code] : g_normal[code];
	if (g_caps && !extended) {
		if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
		else if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
	}
	if (extended && code == 0x35) c = '/';    /* keypad divide */
	if (extended && code == 0x1C) c = '\n';   /* keypad enter  */
	if (g_control) {
		char l = g_normal[code];
		if (l >= 'a' && l <= 'z') c = (char)(KEY_CTRL_BASE + (l - 'a' + 1));
	}
	if (c) queue_push((uint8_t)c);
}

/* USB keyboards send their keys through the same handling */
void keyboard_inject_scancode(uint8_t scancode) {
	int flag = irq_save();
	handle_scancode(scancode);
	irq_restore(flag);
	scheduler_notify_input();
}

static void keyboard_irq(void) {
	/* Data from the keyboard (not the mouse) waiting in the controller */
	while ((inb(0x64) & 0x21) == 0x01) {
		handle_scancode(inb(0x60));
	}
	scheduler_notify_input();
}

void keyboard_init(void) {
	if (g_installed) return;
	g_installed = 1;
	irq_install(1, keyboard_irq);
}

void keyboard_discard_pending(void) {
	int flag = irq_save();
	g_tail = g_head;
	irq_restore(flag);
}

bool keyboard_poll_key(uint32_t* out_key) {
	if (!g_installed) {
		/* Before interrupts are running: read the controller directly */
		uint8_t status = inb(0x64);
		if ((status & 1) == 0 || (status & 0x20) != 0) return false;
		handle_scancode(inb(0x60));
	}
	int flag = irq_save();
	bool got = false;
	if (g_tail != g_head) {
		*out_key = g_queue[g_tail];
		g_tail = (g_tail + 1) % QUEUE_SIZE;
		got = true;
	}
	irq_restore(flag);
	return got;
}

/* Character interface for the text console: keys with flags or beyond
 * one byte are skipped */
bool keyboard_poll(char* out_char) {
	uint32_t key;
	while (keyboard_poll_key(&key)) {
		if (key & KEY_SHIFT_FLAG) key &= ~(uint32_t)KEY_SHIFT_FLAG;
		if (key > 0xFF || key == KEY_SUPER) continue;
		*out_char = (char)key;
		return true;
	}
	return false;
}
