// SPDX-License-Identifier: GPL-2.0-only
/*
 * The system disk: a USB flash drive while one is plugged in, otherwise
 * the ATA disk. The FAT driver reads and writes through these functions.
 */
#include <kernel/storage.h>
#include <kernel/usb.h>
#include <kernel/fat_filesystem.h>

void storage_initialize(void) { ata_initialize(); }

int storage_is_usb(void) { return usb_storage_present(); }

int storage_present(void) {
	return usb_storage_present() || ata_present();
}

const char* storage_model(void) {
	return usb_storage_present() ? usb_storage_model() : ata_model();
}

uint32_t storage_sector_count(void) {
	return usb_storage_present() ? usb_storage_sector_count() : ata_sector_count();
}

int storage_read_sectors(uint32_t sector, uint32_t count, void* buffer) {
	if (usb_storage_present()) return usb_storage_read(sector, count, buffer);
	return ata_read_sectors(sector, count, buffer);
}

int storage_write_sectors(uint32_t sector, uint32_t count, const void* buffer) {
	if (usb_storage_present()) return usb_storage_write(sector, count, buffer);
	return ata_write_sectors(sector, count, buffer);
}

void storage_changed(void) {
	fat_forget_volume();
}
