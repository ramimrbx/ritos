// SPDX-License-Identifier: GPL-2.0-only
/*
 * The hardware list shown in Settings > Devices: the devices that have a
 * driver, then everything else on the PCI bus by kind.
 */
#include <kernel/devices.h>
#include <kernel/pci.h>
#include <kernel/net.h>
#include <kernel/usb.h>
#include <kernel/storage.h>
#include <kernel/framebuffer.h>
#include <kernel/debug_log.h>

typedef struct { char* out; int max; int at; } text_t;

static void put(text_t* t, const char* s) {
	while (*s && t->at < t->max - 1) t->out[t->at++] = *s++;
	t->out[t->at] = '\0';
}

static void put_number(text_t* t, uint32_t v) {
	char s[16];
	format_decimal(s, v);
	put(t, s);
}

static void put_hex4(text_t* t, uint32_t v) {
	char s[5];
	for (int i = 3; i >= 0; i--) { s[i] = "0123456789abcdef"[v & 15]; v >>= 4; }
	s[4] = '\0';
	put(t, s);
}

static const char* pci_kind(const pci_device_t* d) {
	switch (d->class_code) {
	case 0x01: return d->subclass == 0x06 ? "SATA controller" : d->subclass == 0x08 ? "NVMe controller" : "Storage controller";
	case 0x02: return d->subclass == 0x80 ? "Wireless network" : "Network controller";
	case 0x03: return "Display controller";
	case 0x04: return d->subclass == 0x03 ? "Audio device" : "Multimedia device";
	case 0x06: return "Bridge";
	case 0x0C:
		if (d->subclass == 0x03) {
			switch (d->prog_if) {
			case 0x00: return "USB 1.1 controller (UHCI)";
			case 0x10: return "USB 1.1 controller (OHCI)";
			case 0x20: return "USB 2 controller (EHCI)";
			case 0x30: return "USB 3 controller (xHCI)";
			}
			return "USB controller";
		}
		return d->subclass == 0x05 ? "SMBus" : "Serial bus controller";
	case 0x0D: return "Wireless controller";
	}
	return "Device";
}

static int visit(const pci_device_t* d, void* context) {
	text_t* t = (text_t*)context;
	if (d->class_code == 0x06) return 0;          /* bridges: not interesting */
	put(t, "PCI|");
	put(t, pci_kind(d));
	put(t, "|");
	put_hex4(t, d->vendor);
	put(t, ":");
	put_hex4(t, d->device);
	if (d->class_code == 0x0C && d->subclass == 0x03) {
		put(t, d->prog_if == 0x30 ? (usb_controller_present() ? ", in use" : ", not started")
		                          : ", no driver yet");
	}
	if (d->class_code == 0x02 && d->subclass == 0x80) put(t, ", no driver yet");
	if (d->class_code == 0x0D) put(t, ", no driver yet");
	put(t, "\n");
	return t->at >= t->max - 64;
}

int device_list(char* out, int max) {
	if (max <= 0) return 0;
	text_t t = { out, max, 0 };
	out[0] = '\0';

	put(&t, "Display|");
	put_number(&t, (uint32_t)fb_get_width());
	put(&t, " x ");
	put_number(&t, (uint32_t)fb_get_height());
	put(&t, "|");
	put_number(&t, fb_hw_video_memory() / (1024 * 1024));
	put(&t, " MB video memory\n");

	net_info_t net;
	if (net_info(&net)) {
		put(&t, "Network|");
		put(&t, net.adapter);
		put(&t, "|");
		put(&t, net.link ? (net.configured ? "connected" : "connecting") : "cable unplugged");
		put(&t, "\n");
	}

	if (storage_present()) {
		put(&t, "Disk|");
		put(&t, storage_model()[0] ? storage_model() : "Disk");
		put(&t, "|");
		put_number(&t, storage_sector_count() / 2048);
		put(&t, storage_is_usb() ? " MB, USB\n" : " MB\n");
	}

	char usb[1024];
	if (usb_describe(usb, sizeof(usb)) > 0) put(&t, usb);

	pci_scan(visit, &t);
	return t.at;
}
