/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef KERNEL_STORAGE_H
#define KERNEL_STORAGE_H

/*
 * Portable block-storage interface. Each architecture port implements it
 * for its disk hardware (x86: ATA PIO in architecture/x86/drivers/).
 * Sectors are always 512 bytes.
 */

#include "types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define STORAGE_SECTOR_BYTES 512

/* Probe for a disk. Safe to call repeatedly; detection runs once. */
void storage_initialize(void);

/* 1 if a disk was detected */
int storage_present(void);

/* Human-readable model name of the detected disk ("" if none) */
const char* storage_model(void);

/* Total addressable sectors (0 if none) */
uint32_t storage_sector_count(void);

/* Read/write whole sectors. Return 1 on success, 0 on failure. */
int storage_read_sectors(uint32_t sector, uint32_t count, void* buffer);
int storage_write_sectors(uint32_t sector, uint32_t count, const void* buffer);

/* The disk changed (a flash drive was plugged in or out) */
void storage_changed(void);
/* 1 when the disk in use is a USB drive */
int  storage_is_usb(void);

/* The ATA disk behind the functions above when no USB drive is in */
void        ata_initialize(void);
int         ata_present(void);
const char* ata_model(void);
uint32_t    ata_sector_count(void);
int         ata_read_sectors(uint32_t sector, uint32_t count, void* buffer);
int         ata_write_sectors(uint32_t sector, uint32_t count, const void* buffer);

#ifdef __cplusplus
}
#endif

#endif
