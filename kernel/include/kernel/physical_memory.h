/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef KERNEL_PHYSICAL_MEMORY_H
#define KERNEL_PHYSICAL_MEMORY_H

/* Page-frame allocator. Tracks every 4 KiB frame of RAM the firmware
 * reported as usable, below KERNEL_IDENTITY_END. */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PAGE_SIZE 4096u

#define MEMORY_REGION_USABLE   1
#define MEMORY_REGION_RESERVED 2

typedef struct {
	uint64_t base;
	uint64_t length;
	uint32_t type;      /* MEMORY_REGION_* */
} memory_region_t;

#define MAX_MEMORY_REGIONS 32

/* Filled from the bootloader's memory map before pmm_init(). */
extern memory_region_t g_memory_regions[MAX_MEMORY_REGIONS];
extern int             g_memory_region_count;

/* Mark usable RAM free, except everything below reserved_end (kernel
 * image, kernel heap, firmware data). */
void     pmm_init(uint32_t reserved_end);

uint32_t pmm_alloc_frame(void);          /* physical address, 0 if none */
void     pmm_free_frame(uint32_t frame);
uint32_t pmm_alloc_contiguous(uint32_t count);   /* first frame, 0 if none */
void     pmm_free_contiguous(uint32_t address, uint32_t count);

uint32_t pmm_total_bytes(void);          /* usable RAM seen at boot     */
uint32_t pmm_free_bytes(void);
uint32_t pmm_highest_address(void);      /* end of the highest region   */

#ifdef __cplusplus
}
#endif

#endif
