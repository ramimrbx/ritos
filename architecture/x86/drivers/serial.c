// SPDX-License-Identifier: GPL-2.0-only
#include <kernel/debug_log.h>
#include <kernel/interrupts.h>
#include <kernel/input_output.h>

#define COM1 0x3F8

static int g_ready = 0;

void debug_log_init(void) {
	outb(COM1 + 1, 0x00);   /* no UART interrupts */
	outb(COM1 + 3, 0x80);   /* DLAB on */
	outb(COM1 + 0, 0x03);   /* 38400 baud */
	outb(COM1 + 1, 0x00);
	outb(COM1 + 3, 0x03);   /* 8N1 */
	outb(COM1 + 2, 0xC7);   /* FIFO */
	outb(COM1 + 4, 0x0B);
	g_ready = 1;
}

static void put(char c) {
	uint32_t guard = 100000;
	while ((inb(COM1 + 5) & 0x20) == 0 && --guard) {}
	outb(COM1, (uint8_t)c);
}

void debug_log(const char* text) {
	if (!g_ready) return;
	/* Several threads may log; keep each message in one piece */
	int flag = irq_save();
	while (*text) {
		if (*text == '\n') put('\r');
		put(*text++);
	}
	irq_restore(flag);
}

void format_hex(char* out, uint32_t value) {
	out[0] = '0'; out[1] = 'x';
	for (int i = 0; i < 8; i++) {
		uint32_t n = (value >> (28 - i * 4)) & 0xF;
		out[2 + i] = (char)(n < 10 ? '0' + n : 'A' + n - 10);
	}
	out[10] = '\0';
}

void format_decimal(char* out, uint32_t value) {
	char tmp[12];
	int n = 0;
	do { tmp[n++] = (char)('0' + value % 10); value /= 10; } while (value);
	for (int i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
	out[n] = '\0';
}

void debug_log_hex(uint32_t value) {
	char b[11];
	format_hex(b, value);
	debug_log(b);
}

void debug_log_decimal(uint32_t value) {
	char b[12];
	format_decimal(b, value);
	debug_log(b);
}
