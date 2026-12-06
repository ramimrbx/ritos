/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef KERNEL_USB_INTERNAL_H
#define KERNEL_USB_INTERNAL_H

/*
 * Between the USB core (usb.c: devices, keyboards, mice, flash drives)
 * and the xHCI host controller driver (xhci.c). Every call below must be
 * made while holding the USB lock (usb_lock / usb_unlock).
 */

#include <stdint.h>
#include <kernel/pci.h>

#define USB_SPEED_FULL  1
#define USB_SPEED_LOW   2
#define USB_SPEED_HIGH  3
#define USB_SPEED_SUPER 4

#define USB_TRANSFER_CONTROL   0
#define USB_TRANSFER_BULK      2
#define USB_TRANSFER_INTERRUPT 3

void usb_lock(void);
void usb_unlock(void);

/* Controller */
int  xhci_start(const pci_device_t* pci);    /* 1 when running */
int  xhci_port_count(void);
/* Port state: 0 nothing, 1 device present; *changed set on plug/unplug */
int  xhci_port_status(int port, int* changed);
/* Reset (when needed) and enable a port; the device's speed, or 0 */
int  xhci_port_enable(int port);

/* Devices: a slot is the controller's handle for one device */
int  xhci_slot_create(int port, int speed);  /* slot id > 0 (addressed) */
void xhci_slot_destroy(int slot);
int  xhci_set_max_packet0(int slot, int max_packet);

/* Control transfer on endpoint 0; bytes moved into/out of data, or -1 */
int  xhci_control(int slot, uint8_t request_type, uint8_t request, uint16_t value,
                  uint16_t index, uint16_t length, void* data);

/* Bulk or interrupt endpoint (address with bit 7 = IN) */
int  xhci_endpoint_add(int slot, uint8_t address, int type, int max_packet, int interval);
/* Blocking transfer; bytes moved, or -1 (-2 when the endpoint stalled) */
int  xhci_transfer(int slot, uint8_t address, void* data, int length, int timeout_ms);
/* Queue a transfer and check on it later (keyboards, mice) */
int  xhci_submit(int slot, uint8_t address, void* data, int length);
/* -1 still running, otherwise bytes received (or -2 failed) */
int  xhci_poll(int slot, uint8_t address);
/* Clear a stalled endpoint */
int  xhci_endpoint_reset(int slot, uint8_t address);

/* Handle finished work reported by the controller */
void xhci_process_events(void);

/* Memory a device reaches by DMA (identity mapped, zeroed) */
void* usb_dma_alloc(uint32_t size, uint32_t align);

#endif
