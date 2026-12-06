// SPDX-License-Identifier: GPL-2.0-only
/*
 * USB devices: finding them on the controller's ports, and the drivers for
 * keyboards and mice (HID) and flash drives (mass storage, SCSI commands
 * over bulk-only transport).
 *
 * The "usb" kernel thread looks at the ports for plugged and unplugged
 * devices and collects keyboard and mouse reports. Keyboards feed the same
 * key handling as the PS/2 keyboard, mice and tablets the same pointer.
 * A flash drive becomes the system's disk while it is plugged in (the Disk
 * place in File Manager).
 */
#include <kernel/usb.h>
#include <kernel/storage.h>
#include <kernel/keyboard.h>
#include <kernel/mouse.h>
#include <kernel/memory.h>
#include <kernel/string.h>
#include <kernel/debug_log.h>
#include <kernel/interrupts.h>
#include <kernel/scheduler.h>
#include "usb_internal.h"

/* ── The USB lock ─────────────────────────────────────────────────────── */

static volatile int g_locked;

void usb_lock(void) {
	for (;;) {
		int flag = irq_save();
		if (!g_locked) { g_locked = 1; irq_restore(flag); return; }
		irq_restore(flag);
		scheduler_yield();
	}
}

void usb_unlock(void) { g_locked = 0; }

/* ── Devices ──────────────────────────────────────────────────────────── */

enum { KIND_OTHER, KIND_KEYBOARD, KIND_MOUSE, KIND_STORAGE, KIND_HUB };

typedef struct {
	int   offset, size;          /* bits */
	int   minimum, maximum;
	int   relative;
	int   present;
} hid_field_t;

typedef struct {
	int      used;
	int      port, slot, speed;
	int      kind;
	uint16_t vendor, product;
	uint8_t  class_code;
	char     name[48];

	/* keyboard and mouse */
	uint8_t  interface;
	uint8_t  in_endpoint;
	int      in_size;
	uint8_t* report;
	uint8_t  last_keys[8];
	uint8_t  repeat_usage;
	uint32_t repeat_at;
	int      report_id;          /* 0: the reports carry no id */
	hid_field_t x, y, wheel, buttons;
	int      button_count;

	/* flash drive */
	uint8_t  bulk_in, bulk_out;
	uint32_t blocks, block_size;
	uint32_t tag;
	int      lun;
} usb_device_t;

#define MAX_DEVICES 16

static usb_device_t g_devices[MAX_DEVICES];
static int          g_running;
static usb_device_t* g_storage;      /* the flash drive used as the disk */
static uint8_t*     g_io;            /* DMA buffer for disk transfers */
#define IO_BYTES    (64 * 1024)

static uint8_t g_descriptor[512];

static int get_descriptor(int slot, uint8_t type, uint8_t index, uint16_t language,
                          void* out, int length) {
	return xhci_control(slot, 0x80, 6, (uint16_t)((type << 8) | index), language,
	                    (uint16_t)length, out);
}

static void read_string(int slot, uint8_t index, char* out, int max) {
	out[0] = '\0';
	if (!index) return;
	uint8_t buffer[128];
	int n = get_descriptor(slot, 3, index, 0x0409, buffer, sizeof(buffer));
	if (n < 4) return;
	int length = buffer[0] < n ? buffer[0] : n;
	int o = 0;
	for (int i = 2; i + 1 < length && o < max - 1; i += 2) {
		uint16_t c = (uint16_t)(buffer[i] | (buffer[i + 1] << 8));
		out[o++] = (c >= 32 && c < 127) ? (char)c : '?';
	}
	while (o > 0 && out[o - 1] == ' ') o--;
	out[o] = '\0';
}

static void set_name(usb_device_t* d, const char* text) {
	int i = 0;
	while (text[i] && i < (int)sizeof(d->name) - 1) { d->name[i] = text[i]; i++; }
	d->name[i] = '\0';
}

/* ── HID report descriptors (mice, tablets) ───────────────────────────── */

static void hid_parse(usb_device_t* d, const uint8_t* p, int length) {
	int usage_page = 0, logical_min = 0, logical_max = 0, size = 0, count = 0, report_id = 0;
	int usages[16], usage_count = 0, usage_min = -1, usage_max = -1;
	int offset[256];
	memset(offset, 0, sizeof(offset));
	int chosen_id = -1;
	for (int i = 0; i < length; ) {
		uint8_t prefix = p[i];
		if (prefix == 0xFE) { if (i + 1 >= length) break; i += 3 + p[i + 1]; continue; }
		int n = prefix & 3;
		if (n == 3) n = 4;
		if (i + 1 + n > length) break;
		uint32_t value = 0;
		for (int k = 0; k < n; k++) value |= (uint32_t)p[i + 1 + k] << (8 * k);
		int32_t svalue = (int32_t)value;
		if (n == 1) svalue = (int8_t)value;
		else if (n == 2) svalue = (int16_t)value;
		int type = (prefix >> 2) & 3, tag = prefix >> 4;
		i += 1 + n;
		if (type == 1) {                     /* global */
			switch (tag) {
			case 0: usage_page = (int)value; break;
			case 1: logical_min = svalue; break;
			case 2: logical_max = (logical_min >= 0 && n < 4) ? (int)value : svalue; break;
			case 7: size = (int)value; break;
			case 8: report_id = (int)value & 255; d->report_id = 1; break;
			case 9: count = (int)value; break;
			}
		} else if (type == 2) {              /* local */
			if (tag == 0 && usage_count < 16) {
				usages[usage_count++] = n == 4 ? (int)(value & 0xFFFF) : (int)value;
			} else if (tag == 1) usage_min = (int)value;
			else if (tag == 2) usage_max = (int)value;
		} else if (type == 0) {              /* main */
			if (tag == 8) {                  /* input */
				int constant = value & 1, relative = (value >> 2) & 1;
				for (int k = 0; k < count; k++) {
					int usage = -1;
					if (usage_count) usage = usages[k < usage_count ? k : usage_count - 1];
					else if (usage_min >= 0) usage = usage_min + k <= usage_max ? usage_min + k : -1;
					int bit = offset[report_id] + k * size;
					if (constant || usage < 0) continue;
					hid_field_t* f = 0;
					if (usage_page == 1 && usage == 0x30) f = &d->x;
					else if (usage_page == 1 && usage == 0x31) f = &d->y;
					else if (usage_page == 1 && usage == 0x38) f = &d->wheel;
					else if (usage_page == 9 && usage >= 1 && usage <= 3) {
						if (!d->buttons.present || chosen_id == report_id) {
							if (!d->buttons.present) {
								d->buttons.present = 1;
								d->buttons.offset = bit - (usage - 1) * size;
								d->buttons.size = size;
							}
							if (usage > d->button_count) d->button_count = usage;
						}
						continue;
					}
					if (f && !f->present && (chosen_id < 0 || chosen_id == report_id)) {
						chosen_id = report_id;
						f->present = 1;
						f->offset = bit;
						f->size = size;
						f->minimum = logical_min;
						f->maximum = logical_max;
						f->relative = relative;
					}
				}
				offset[report_id] += size * count;
			}
			usage_count = 0; usage_min = usage_max = -1;
		}
	}
	if (d->report_id) d->report_id = chosen_id > 0 ? chosen_id : 1;
}

static int32_t field_value(const hid_field_t* f, const uint8_t* report, int length) {
	if (!f->present || f->size <= 0 || f->size > 32) return 0;
	uint32_t v = 0;
	for (int b = 0; b < f->size; b++) {
		int bit = f->offset + b;
		if (bit / 8 >= length) break;
		if (report[bit / 8] & (1u << (bit % 8))) v |= 1u << b;
	}
	if (f->minimum < 0 && f->size < 32 && (v & (1u << (f->size - 1)))) v |= ~0u << f->size;
	return (int32_t)v;
}

static void mouse_report(usb_device_t* d, const uint8_t* report, int length) {
	if (d->report_id) {
		if (length < 1 || report[0] != d->report_id) return;
		report++; length--;
	}
	uint8_t buttons = 0;
	for (int b = 0; b < d->button_count && b < 3; b++) {
		int bit = d->buttons.offset + b * d->buttons.size;
		if (bit / 8 < length && (report[bit / 8] & (1u << (bit % 8)))) buttons |= (uint8_t)(1u << b);
	}
	int wheel = -field_value(&d->wheel, report, length);
	if (d->x.present && !d->x.relative) {
		int x = field_value(&d->x, report, length), y = field_value(&d->y, report, length);
		mouse_usb_absolute(x - d->x.minimum, d->x.maximum - d->x.minimum,
		                   y - d->y.minimum, d->y.maximum - d->y.minimum, buttons, wheel);
	} else {
		mouse_usb_relative(field_value(&d->x, report, length), field_value(&d->y, report, length),
		                   buttons, wheel);
	}
}

/* ── Keyboards (boot protocol) ────────────────────────────────────────── */

/* HID usage to PS/2 set 1 scan code; 0x80 marks an E0-prefixed key */
static const uint8_t k_usage_scancode[0x68] = {
	0, 0, 0, 0,
	0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26,   /* a-l */
	0x32, 0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D,   /* m-x */
	0x15, 0x2C,                                                               /* y z */
	0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B,               /* 1-0 */
	0x1C, 0x01, 0x0E, 0x0F, 0x39, 0x0C, 0x0D, 0x1A, 0x1B, 0x2B, 0x2B, 0x27,   /* enter..; */
	0x28, 0x29, 0x33, 0x34, 0x35, 0x3A,                                       /* ' ` , . / caps */
	0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42, 0x43, 0x44, 0x57, 0x58,   /* F1-F12 */
	0, 0x46, 0,                                                               /* prtsc scroll pause */
	0xD2, 0xC7, 0xC9, 0xD3, 0xCF, 0xD1, 0xCD, 0xCB, 0xD0, 0xC8,               /* ins..up */
	0x45, 0xB5, 0x37, 0x4A, 0x4E, 0x9C,                                       /* num / * - + enter */
	0x4F, 0x50, 0x51, 0x4B, 0x4C, 0x4D, 0x47, 0x48, 0x49, 0x52, 0x53,         /* keypad 1-9 0 . */
	0x56, 0xDD, 0, 0,                                                         /* \ menu */
};

static const uint8_t k_modifier_scancode[8] = { 0x1D, 0x2A, 0x38, 0xDB, 0x9D, 0x36, 0xB8, 0xDC };

static void key_event(uint8_t scancode, int released) {
	if (!scancode) return;
	if (scancode & 0x80) keyboard_inject_scancode(0xE0);
	keyboard_inject_scancode((uint8_t)((scancode & 0x7F) | (released ? 0x80 : 0)));
}

static void keyboard_report(usb_device_t* d, const uint8_t* r, int length) {
	if (length < 8) return;
	if (r[2] == 1) return;                       /* too many keys at once */
	uint8_t changed = (uint8_t)(r[0] ^ d->last_keys[0]);
	for (int b = 0; b < 8; b++)
		if (changed & (1u << b)) key_event(k_modifier_scancode[b], !(r[0] & (1u << b)));
	for (int i = 2; i < 8; i++) {            /* released */
		uint8_t u = d->last_keys[i];
		if (!u) continue;
		int still = 0;
		for (int k = 2; k < 8; k++) if (r[k] == u) still = 1;
		if (!still && u < sizeof(k_usage_scancode)) {
			key_event(k_usage_scancode[u], 1);
			if (d->repeat_usage == u) d->repeat_usage = 0;
		}
	}
	for (int i = 2; i < 8; i++) {            /* pressed */
		uint8_t u = r[i];
		if (!u) continue;
		int before = 0;
		for (int k = 2; k < 8; k++) if (d->last_keys[k] == u) before = 1;
		if (!before && u < sizeof(k_usage_scancode)) {
			key_event(k_usage_scancode[u], 0);
			d->repeat_usage = u;
			d->repeat_at = timer_milliseconds() + 500;
		}
	}
	memcpy(d->last_keys, r, 8);
}

static void keyboard_repeat(usb_device_t* d, uint32_t now) {
	if (!d->repeat_usage || (int32_t)(now - d->repeat_at) < 0) return;
	key_event(k_usage_scancode[d->repeat_usage], 0);
	d->repeat_at = now + 33;
}

/* ── Flash drives (bulk-only transport, SCSI) ─────────────────────────── */

/* One SCSI command; data moves through g_io. 0 on success. */
static int scsi(usb_device_t* d, const uint8_t* command, int command_length,
                int data_length, int in) {
	static uint8_t* cbw;
	if (!cbw && !(cbw = (uint8_t*)usb_dma_alloc(64, 64))) return -1;
	memset(cbw, 0, 31);
	cbw[0] = 'U'; cbw[1] = 'S'; cbw[2] = 'B'; cbw[3] = 'C';
	uint32_t tag = ++d->tag;
	memcpy(cbw + 4, &tag, 4);
	memcpy(cbw + 8, &data_length, 4);
	cbw[12] = in ? 0x80 : 0;
	cbw[13] = (uint8_t)d->lun;
	cbw[14] = (uint8_t)command_length;
	memcpy(cbw + 15, command, (size_t)command_length);
	int result = -1;
	if (xhci_transfer(d->slot, d->bulk_out, cbw, 31, 3000) != 31) goto done;
	if (data_length) {
		int n = xhci_transfer(d->slot, in ? d->bulk_in : d->bulk_out, g_io, data_length, 10000);
		if (n == -2) {
			xhci_endpoint_reset(d->slot, in ? d->bulk_in : d->bulk_out);
			xhci_control(d->slot, 0x02, 1, 0, in ? d->bulk_in : d->bulk_out, 0, 0);
		} else if (n < 0) goto done;
	}
	{
		uint8_t* csw = cbw;
		int n = xhci_transfer(d->slot, d->bulk_in, csw, 13, 5000);
		if (n == -2) {
			xhci_endpoint_reset(d->slot, d->bulk_in);
			xhci_control(d->slot, 0x02, 1, 0, d->bulk_in, 0, 0);
			n = xhci_transfer(d->slot, d->bulk_in, csw, 13, 5000);
		}
		if (n != 13 || csw[0] != 'U' || csw[3] != 'S') goto done;
		result = csw[12];            /* 0 passed, 1 failed, 2 phase error */
	}
done:
	return result;
}

static int storage_start(usb_device_t* d) {
	if (!g_io && !(g_io = (uint8_t*)usb_dma_alloc(IO_BYTES, 65536))) return 0;
	uint8_t inquiry[6] = { 0x12, 0, 0, 0, 36, 0 };
	if (scsi(d, inquiry, 6, 36, 1) == 0) {
		char vendor[9], product[17];
		memcpy(vendor, g_io + 8, 8); vendor[8] = '\0';
		memcpy(product, g_io + 16, 16); product[16] = '\0';
		for (int i = 7; i >= 0 && vendor[i] == ' '; i--) vendor[i] = '\0';
		for (int i = 15; i >= 0 && product[i] == ' '; i--) product[i] = '\0';
		if (!d->name[0]) {
			char name[48];
			int n = 0;
			for (int i = 0; vendor[i] && n < 46; i++) name[n++] = vendor[i];
			if (n) name[n++] = ' ';
			for (int i = 0; product[i] && n < 47; i++) name[n++] = product[i];
			name[n] = '\0';
			set_name(d, name);
		}
	}
	for (int attempt = 0; attempt < 20; attempt++) {
		uint8_t ready[6] = { 0, 0, 0, 0, 0, 0 };
		if (scsi(d, ready, 6, 0, 0) == 0) break;
		uint8_t sense[6] = { 0x03, 0, 0, 0, 18, 0 };
		scsi(d, sense, 6, 18, 1);
		uint32_t start = timer_milliseconds();
		while (timer_milliseconds() - start < 100) scheduler_yield();
	}
	uint8_t capacity[10] = { 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
	if (scsi(d, capacity, 10, 8, 1) != 0) return 0;
	uint32_t last = ((uint32_t)g_io[0] << 24) | ((uint32_t)g_io[1] << 16) | ((uint32_t)g_io[2] << 8) | g_io[3];
	uint32_t size = ((uint32_t)g_io[4] << 24) | ((uint32_t)g_io[5] << 16) | ((uint32_t)g_io[6] << 8) | g_io[7];
	if (size != 512) {
		debug_log("usb: drives with sectors other than 512 bytes are not supported\n");
		return 0;
	}
	d->blocks = last + 1;
	d->block_size = size;
	return 1;
}

static int storage_io(usb_device_t* d, uint32_t sector, uint32_t count, void* buffer, int write) {
	uint8_t* bytes = (uint8_t*)buffer;
	while (count) {
		uint32_t n = count > IO_BYTES / 512 ? IO_BYTES / 512 : count;
		uint8_t command[10] = { write ? 0x2A : 0x28, 0,
			(uint8_t)(sector >> 24), (uint8_t)(sector >> 16), (uint8_t)(sector >> 8), (uint8_t)sector,
			0, (uint8_t)(n >> 8), (uint8_t)n, 0 };
		if (write) memcpy(g_io, bytes, n * 512);
		int ok = 0;
		for (int attempt = 0; attempt < 3 && !ok; attempt++)
			ok = scsi(d, command, 10, (int)(n * 512), !write) == 0;
		if (!ok) return 0;
		if (!write) memcpy(bytes, g_io, n * 512);
		bytes += n * 512;
		sector += n;
		count -= n;
	}
	return 1;
}

int usb_storage_present(void) { return g_storage != 0; }

const char* usb_storage_model(void) { return g_storage ? g_storage->name : ""; }

uint32_t usb_storage_sector_count(void) { return g_storage ? g_storage->blocks : 0; }

int usb_storage_read(uint32_t sector, uint32_t count, void* buffer) {
	usb_lock();
	int ok = g_storage && sector + count <= g_storage->blocks &&
	         storage_io(g_storage, sector, count, buffer, 0);
	usb_unlock();
	return ok;
}

int usb_storage_write(uint32_t sector, uint32_t count, const void* buffer) {
	usb_lock();
	int ok = g_storage && sector + count <= g_storage->blocks &&
	         storage_io(g_storage, sector, count, (void*)buffer, 1);
	usb_unlock();
	return ok;
}

/* ── Plugging in ──────────────────────────────────────────────────────── */

static void attach(int port) {
	int speed = xhci_port_enable(port);
	if (!speed) return;
	int slot = xhci_slot_create(port, speed);
	if (!slot) return;

	uint8_t* desc = g_descriptor;
	if (get_descriptor(slot, 1, 0, 0, desc, 8) < 8) { xhci_slot_destroy(slot); return; }
	int max_packet = desc[7];
	if (speed >= USB_SPEED_SUPER) max_packet = 1 << desc[7];
	if ((speed == USB_SPEED_FULL || speed == USB_SPEED_LOW) && max_packet != 8 && max_packet)
		xhci_set_max_packet0(slot, max_packet);
	if (get_descriptor(slot, 1, 0, 0, desc, 18) < 18) { xhci_slot_destroy(slot); return; }

	usb_device_t* d = 0;
	for (int i = 0; i < MAX_DEVICES; i++) if (!g_devices[i].used) { d = &g_devices[i]; break; }
	if (!d) { xhci_slot_destroy(slot); return; }
	memset(d, 0, sizeof(*d));
	d->used = 1;
	d->port = port;
	d->slot = slot;
	d->speed = speed;
	d->vendor = (uint16_t)(desc[8] | (desc[9] << 8));
	d->product = (uint16_t)(desc[10] | (desc[11] << 8));
	d->class_code = desc[4];
	uint8_t product_string = desc[15];
	read_string(slot, product_string, d->name, sizeof(d->name));

	/* Configuration: interfaces and their endpoints */
	if (get_descriptor(slot, 2, 0, 0, desc, 9) < 9) return;
	int total = desc[2] | (desc[3] << 8);
	if (total > (int)sizeof(g_descriptor)) total = sizeof(g_descriptor);
	if (get_descriptor(slot, 2, 0, 0, desc, total) < total) return;
	uint8_t configuration = desc[5];
	if (xhci_control(slot, 0x00, 9, configuration, 0, 0, 0) < 0) return;

	int interface_class = -1, interface_sub = 0, interface_protocol = 0, interface_number = 0;
	int chosen = 0;
	for (int i = 0; i + 2 <= total && !chosen; ) {
		int length = desc[i], type = desc[i + 1];
		if (length < 2 || i + length > total) break;
		if (type == 4 && length >= 9) {
			interface_number = desc[i + 2];
			interface_class = desc[i + 5];
			interface_sub = desc[i + 6];
			interface_protocol = desc[i + 7];
			if (interface_class == 9) d->kind = KIND_HUB;
		} else if (type == 5 && length >= 7) {
			uint8_t address = desc[i + 2];
			int attributes = desc[i + 3] & 3;
			int packet = (desc[i + 4] | (desc[i + 5] << 8)) & 0x7FF;
			int interval = desc[i + 6];
			if (interface_class == 3 && attributes == 3 && (address & 0x80) && !d->in_endpoint) {
				d->interface = (uint8_t)interface_number;
				d->in_endpoint = address;
				d->in_size = packet > 64 ? 64 : packet;
				if (!xhci_endpoint_add(slot, address, USB_TRANSFER_INTERRUPT, packet, interval)) break;
				if (interface_sub == 1 && interface_protocol == 1) {
					/* Boot keyboard: fixed 8-byte reports */
					xhci_control(slot, 0x21, 0x0B, 0, (uint16_t)interface_number, 0, 0);
					d->kind = KIND_KEYBOARD;
				} else {
					/* Mouse or tablet: read what its reports hold */
					uint8_t* hid = (uint8_t*)kmalloc(1024);
					int n = hid ? xhci_control(slot, 0x81, 6, 0x2200, (uint16_t)interface_number, 1024, hid) : -1;
					if (n > 0) hid_parse(d, hid, n);
					if (hid) kfree(hid);
					if (d->x.present && d->y.present) d->kind = KIND_MOUSE;
				}
				xhci_control(slot, 0x21, 0x0A, 0, (uint16_t)interface_number, 0, 0);   /* no idle repeats */
				if (d->kind == KIND_KEYBOARD || d->kind == KIND_MOUSE) chosen = 1;
			} else if (interface_class == 8 && interface_sub == 6 && interface_protocol == 0x50 && attributes == 2) {
				if (address & 0x80) { if (!d->bulk_in) { d->bulk_in = address; xhci_endpoint_add(slot, address, USB_TRANSFER_BULK, packet, 0); } }
				else if (!d->bulk_out) { d->bulk_out = address; xhci_endpoint_add(slot, address, USB_TRANSFER_BULK, packet, 0); }
				if (d->bulk_in && d->bulk_out) { d->kind = KIND_STORAGE; chosen = 1; }
			}
		}
		i += length;
	}

	if (d->kind == KIND_KEYBOARD || d->kind == KIND_MOUSE) {
		d->report = (uint8_t*)usb_dma_alloc(64, 64);
		if (d->report) xhci_submit(slot, d->in_endpoint, d->report, d->in_size);
		if (!d->name[0]) set_name(d, d->kind == KIND_KEYBOARD ? "USB keyboard" : "USB mouse");
	} else if (d->kind == KIND_STORAGE) {
		if (storage_start(d)) {
			if (!d->name[0]) set_name(d, "USB drive");
			if (!g_storage) { g_storage = d; storage_changed(); }
		} else {
			d->kind = KIND_OTHER;
		}
	}
	if (!d->name[0]) set_name(d, d->kind == KIND_HUB ? "USB hub" : "USB device");

	static const char* k_kinds[] = { "device", "keyboard", "mouse", "drive", "hub" };
	debug_log("usb: port ");
	debug_log_decimal((uint32_t)port);
	debug_log(": ");
	debug_log(k_kinds[d->kind]);
	debug_log(" - ");
	debug_log(d->name);
	debug_log("\n");
}

static void detach(int port) {
	for (int i = 0; i < MAX_DEVICES; i++) {
		usb_device_t* d = &g_devices[i];
		if (!d->used || d->port != port) continue;
		debug_log("usb: unplugged ");
		debug_log(d->name);
		debug_log("\n");
		if (d == g_storage) {
			g_storage = 0;
			/* another drive still plugged in takes over */
			for (int k = 0; k < MAX_DEVICES; k++)
				if (&g_devices[k] != d && g_devices[k].used && g_devices[k].kind == KIND_STORAGE) { g_storage = &g_devices[k]; break; }
			storage_changed();
		}
		if (d->kind == KIND_MOUSE) mouse_usb_relative(0, 0, 0, 0);
		xhci_slot_destroy(d->slot);
		d->used = 0;
	}
}

static void usb_thread(void* argument) {
	(void)argument;
	uint32_t last_ports = 0;
	for (;;) {
		usb_lock();
		xhci_process_events();
		uint32_t now = timer_milliseconds();
		int any_input = 0;
		for (int i = 0; i < MAX_DEVICES; i++) {
			usb_device_t* d = &g_devices[i];
			if (!d->used || !d->report) continue;
			any_input = 1;
			int n = xhci_poll(d->slot, d->in_endpoint);
			if (n >= 0) {
				if (d->kind == KIND_KEYBOARD) keyboard_report(d, d->report, n);
				else mouse_report(d, d->report, n);
				xhci_submit(d->slot, d->in_endpoint, d->report, d->in_size);
			} else if (n == -2 || n == -3) {
				xhci_endpoint_reset(d->slot, d->in_endpoint);
				xhci_submit(d->slot, d->in_endpoint, d->report, d->in_size);
			}
			if (d->kind == KIND_KEYBOARD) keyboard_repeat(d, now);
		}
		if (now - last_ports > 300) {
			last_ports = now;
			for (int p = 1; p <= xhci_port_count(); p++) {
				int changed = 0;
				int present = xhci_port_status(p, &changed);
				if (!changed) continue;
				int known = 0;
				for (int i = 0; i < MAX_DEVICES; i++)
					if (g_devices[i].used && g_devices[i].port == p) known = 1;
				/* (a reset we did ourselves also reports a change) */
				if (present && known) continue;
				if (known) detach(p);
				if (present) attach(p);
			}
		}
		usb_unlock();
		scheduler_sleep_ms(any_input ? 2 : 20);
	}
}

void usb_init(void) {
	pci_device_t pci;
	for (int i = 0; pci_find_class(0x0C, 0x03, 0x30, i, &pci); i++) {
		if (g_running) {
			debug_log("usb: only the first xHCI controller is used\n");
			break;
		}
		if (xhci_start(&pci)) g_running = 1;
	}
	if (!g_running) {
		if (pci_find_class(0x0C, 0x03, -1, 0, &pci))
			debug_log("usb: found only older USB controllers (UHCI/OHCI/EHCI), which are not supported\n");
		return;
	}
	thread_create_kernel("usb", usb_thread, 0);
}

int usb_describe(char* out, int max) {
	static const char* k_kinds[] = { "USB device", "Keyboard", "Mouse", "USB drive", "USB hub" };
	int at = 0;
	if (max <= 0) return 0;
	out[0] = '\0';
	usb_lock();
	for (int i = 0; i < MAX_DEVICES; i++) {
		usb_device_t* d = &g_devices[i];
		if (!d->used) continue;
		const char* parts[4] = { k_kinds[d->kind], "|", d->name, "|" };
		for (int k = 0; k < 4; k++)
			for (const char* c = parts[k]; *c && at < max - 1; c++) out[at++] = *c;
		const char* speed = d->speed == USB_SPEED_SUPER ? "USB 3" : d->speed == USB_SPEED_HIGH ? "USB 2" : "USB 1.1";
		for (const char* c = speed; *c && at < max - 1; c++) out[at++] = *c;
		if (d->kind == KIND_STORAGE && d->blocks) {
			char t[16];
			const char* mb = ", ";
			for (const char* c = mb; *c && at < max - 1; c++) out[at++] = *c;
			format_decimal(t, d->blocks / 2048);
			for (const char* c = t; *c && at < max - 1; c++) out[at++] = *c;
			for (const char* c = " MB"; *c && at < max - 1; c++) out[at++] = *c;
		}
		if (at < max - 1) out[at++] = '\n';
	}
	out[at] = '\0';
	usb_unlock();
	return at;
}

int usb_controller_present(void) { return g_running; }
