// SPDX-License-Identifier: GPL-2.0-only
/*
 * PCI configuration access through the legacy 0xCF8/0xCFC mechanism, which
 * every PC chipset and virtual machine provides.
 */
#include <kernel/pci.h>
#include <kernel/input_output.h>
#include <kernel/interrupts.h>

#define PCI_ADDRESS 0xCF8
#define PCI_DATA    0xCFC

static uint32_t address(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset) {
	return 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) |
	       ((uint32_t)function << 8) | (offset & 0xFC);
}

static uint32_t raw_read(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset) {
	int flag = irq_save();
	outl(PCI_ADDRESS, address(bus, slot, function, offset));
	uint32_t v = inl(PCI_DATA);
	irq_restore(flag);
	return v;
}

uint32_t pci_read32(const pci_device_t* d, uint8_t offset) {
	return raw_read(d->bus, d->slot, d->function, offset);
}

uint16_t pci_read16(const pci_device_t* d, uint8_t offset) {
	return (uint16_t)(pci_read32(d, offset) >> ((offset & 2) * 8));
}

uint8_t pci_read8(const pci_device_t* d, uint8_t offset) {
	return (uint8_t)(pci_read32(d, offset) >> ((offset & 3) * 8));
}

void pci_write32(const pci_device_t* d, uint8_t offset, uint32_t value) {
	int flag = irq_save();
	outl(PCI_ADDRESS, address(d->bus, d->slot, d->function, offset));
	outl(PCI_DATA, value);
	irq_restore(flag);
}

void pci_write16(const pci_device_t* d, uint8_t offset, uint16_t value) {
	uint32_t old = pci_read32(d, offset);
	int shift = (offset & 2) * 8;
	old &= ~(0xFFFFu << shift);
	old |= (uint32_t)value << shift;
	pci_write32(d, offset, old);
}

static void fill(pci_device_t* d, uint8_t bus, uint8_t slot, uint8_t function, uint32_t id) {
	d->bus = bus; d->slot = slot; d->function = function;
	d->vendor = (uint16_t)id;
	d->device = (uint16_t)(id >> 16);
	uint32_t cls = raw_read(bus, slot, function, 0x08);
	d->class_code = (uint8_t)(cls >> 24);
	d->subclass   = (uint8_t)(cls >> 16);
	d->prog_if    = (uint8_t)(cls >> 8);
	d->irq_line   = (uint8_t)raw_read(bus, slot, function, 0x3C);
}

void pci_scan(int (*visit)(const pci_device_t* d, void* context), void* context) {
	for (int bus = 0; bus < 256; bus++) {
		for (int slot = 0; slot < 32; slot++) {
			uint32_t id = raw_read((uint8_t)bus, (uint8_t)slot, 0, 0);
			if ((id & 0xFFFF) == 0xFFFF) continue;
			uint32_t header = raw_read((uint8_t)bus, (uint8_t)slot, 0, 0x0C);
			int functions = (header & 0x00800000u) ? 8 : 1;
			for (int f = 0; f < functions; f++) {
				uint32_t fid = f ? raw_read((uint8_t)bus, (uint8_t)slot, (uint8_t)f, 0) : id;
				if ((fid & 0xFFFF) == 0xFFFF) continue;
				pci_device_t d;
				fill(&d, (uint8_t)bus, (uint8_t)slot, (uint8_t)f, fid);
				if (visit(&d, context)) return;
			}
		}
	}
}

typedef struct {
	int class_code, subclass, prog_if, index, found;
	pci_device_t* out;
} find_t;

static int find_visit(const pci_device_t* d, void* context) {
	find_t* f = (find_t*)context;
	if (f->class_code >= 0 && d->class_code != f->class_code) return 0;
	if (f->subclass >= 0 && d->subclass != f->subclass) return 0;
	if (f->prog_if >= 0 && d->prog_if != f->prog_if) return 0;
	if (f->index-- > 0) return 0;
	*f->out = *d;
	f->found = 1;
	return 1;
}

int pci_find_class(int class_code, int subclass, int prog_if, int index, pci_device_t* out) {
	find_t f = { class_code, subclass, prog_if, index, 0, out };
	pci_scan(find_visit, &f);
	return f.found;
}

uint32_t pci_bar(const pci_device_t* d, int n, int* is_io) {
	uint32_t v = pci_read32(d, (uint8_t)(0x10 + n * 4));
	if (v & 1) { if (is_io) *is_io = 1; return v & ~3u; }
	if (is_io) *is_io = 0;
	if (((v >> 1) & 3) == 2) {
		/* 64-bit: usable only below 4 GiB */
		uint32_t high = pci_read32(d, (uint8_t)(0x10 + n * 4 + 4));
		if (high) return 0;
	}
	return v & ~15u;
}

uint32_t pci_bar_size(const pci_device_t* d, int n) {
	uint8_t offset = (uint8_t)(0x10 + n * 4);
	uint32_t old = pci_read32(d, offset);
	uint16_t command = pci_read16(d, 0x04);
	pci_write16(d, 0x04, (uint16_t)(command & ~3u));   /* no decoding while sizing */
	pci_write32(d, offset, 0xFFFFFFFFu);
	uint32_t mask = pci_read32(d, offset);
	pci_write32(d, offset, old);
	pci_write16(d, 0x04, command);
	mask &= (old & 1) ? ~3u : ~15u;
	if (!mask) return 0;
	return ~mask + 1;
}

void pci_enable(const pci_device_t* d) {
	uint16_t command = pci_read16(d, 0x04);
	command |= 0x0007;          /* I/O space, memory space, bus master */
	command &= (uint16_t)~0x0400u;   /* interrupts may stay enabled */
	pci_write16(d, 0x04, command);
}

typedef struct { char* out; int max; int at; } describe_t;

static void put(describe_t* s, const char* text) {
	while (*text && s->at < s->max - 1) s->out[s->at++] = *text++;
	s->out[s->at] = '\0';
}

static void put_hex(describe_t* s, uint32_t v, int digits) {
	char t[9];
	for (int i = digits - 1; i >= 0; i--) { t[i] = "0123456789abcdef"[v & 15]; v >>= 4; }
	t[digits] = '\0';
	put(s, t);
}

static int describe_visit(const pci_device_t* d, void* context) {
	describe_t* s = (describe_t*)context;
	put_hex(s, d->vendor, 4); put(s, ":"); put_hex(s, d->device, 4);
	put(s, " class "); put_hex(s, d->class_code, 2); put(s, "."); put_hex(s, d->subclass, 2);
	put(s, "."); put_hex(s, d->prog_if, 2); put(s, "\n");
	return s->at >= s->max - 40;
}

int pci_describe(char* out, int max) {
	if (max <= 0) return 0;
	describe_t s = { out, max, 0 };
	out[0] = '\0';
	pci_scan(describe_visit, &s);
	return s.at;
}
