/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef KERNEL_PCI_H
#define KERNEL_PCI_H

/*
 * PCI configuration space. The port implements the accessors; drivers find
 * their devices with pci_find_* and read the base address registers.
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
	uint8_t  bus, slot, function;
	uint16_t vendor, device;
	uint8_t  class_code, subclass, prog_if;
	uint8_t  irq_line;
} pci_device_t;

uint32_t pci_read32(const pci_device_t* d, uint8_t offset);
uint16_t pci_read16(const pci_device_t* d, uint8_t offset);
uint8_t  pci_read8(const pci_device_t* d, uint8_t offset);
void     pci_write32(const pci_device_t* d, uint8_t offset, uint32_t value);
void     pci_write16(const pci_device_t* d, uint8_t offset, uint16_t value);

/* Visit every function on every bus; stop when visit returns non-zero */
void pci_scan(int (*visit)(const pci_device_t* d, void* context), void* context);

/* The index-th function with this class/subclass/interface (-1: any) */
int pci_find_class(int class_code, int subclass, int prog_if, int index, pci_device_t* out);

/* Base address register n: the address (memory or I/O port) and whether
 * it is an I/O port. Sizes 64-bit BARs above 4 GiB as unusable (0). */
uint32_t pci_bar(const pci_device_t* d, int n, int* is_io);
uint32_t pci_bar_size(const pci_device_t* d, int n);

/* Turn on memory/I/O decoding and bus mastering (DMA) */
void pci_enable(const pci_device_t* d);

/* All devices for the system information page: "vendor:device class" lines */
int pci_describe(char* out, int max);

#ifdef __cplusplus
}
#endif

#endif
