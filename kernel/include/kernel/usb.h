/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef KERNEL_USB_H
#define KERNEL_USB_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Find USB host controllers and start the USB thread (call once at boot) */
void usb_init(void);

int usb_controller_present(void);

/* Plugged-in devices: one "kind|name|detail" line each */
int usb_describe(char* out, int max);

/* The flash drive in use as the disk (see storage.h) */
int         usb_storage_present(void);
const char* usb_storage_model(void);
uint32_t    usb_storage_sector_count(void);
int         usb_storage_read(uint32_t sector, uint32_t count, void* buffer);
int         usb_storage_write(uint32_t sector, uint32_t count, const void* buffer);

#ifdef __cplusplus
}
#endif

#endif
