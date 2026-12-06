// SPDX-License-Identifier: GPL-2.0-only
#include <kernel/physical_memory.h>
#include <kernel/user_layout.h>
#include <kernel/interrupts.h>
#include <kernel/string.h>

/*
 * Bitmap frame allocator: one bit per 4 KiB frame below
 * KERNEL_IDENTITY_END, set = in use. Everything starts in use; only RAM the
 * firmware reported as usable and that lies above the kernel's own
 * reservation is released into the pool.
 */

#define FRAME_COUNT (KERNEL_IDENTITY_END / PAGE_SIZE)

memory_region_t g_memory_regions[MAX_MEMORY_REGIONS];
int             g_memory_region_count = 0;

static uint32_t g_bitmap[FRAME_COUNT / 32];
static uint32_t g_free_frames  = 0;
static uint32_t g_total_bytes  = 0;
static uint32_t g_highest      = 0;
static uint32_t g_search_start = 0;   /* word index hint */

static inline void mark_used(uint32_t frame) { g_bitmap[frame >> 5] |=  (1u << (frame & 31)); }
static inline void mark_free(uint32_t frame) { g_bitmap[frame >> 5] &= ~(1u << (frame & 31)); }
static inline int  is_used(uint32_t frame)   { return (g_bitmap[frame >> 5] >> (frame & 31)) & 1; }

void pmm_init(uint32_t reserved_end) {
	memset(g_bitmap, 0xFF, sizeof(g_bitmap));
	g_free_frames = 0;
	g_total_bytes = 0;
	g_highest     = 0;

	for (int i = 0; i < g_memory_region_count; i++) {
		const memory_region_t* r = &g_memory_regions[i];
		uint64_t end64 = r->base + r->length;
		if (end64 > g_highest && r->base < KERNEL_IDENTITY_END)
			g_highest = end64 > KERNEL_IDENTITY_END ? KERNEL_IDENTITY_END : (uint32_t)end64;
		if (r->type != MEMORY_REGION_USABLE) continue;

		uint64_t start = (r->base + PAGE_SIZE - 1) & ~(uint64_t)(PAGE_SIZE - 1);
		uint64_t end   = end64 & ~(uint64_t)(PAGE_SIZE - 1);
		if (end > KERNEL_IDENTITY_END) end = KERNEL_IDENTITY_END;
		if (end > start) g_total_bytes += (uint32_t)(end - start);
		if (start < reserved_end) start = reserved_end;

		for (uint64_t a = start; a < end; a += PAGE_SIZE) {
			uint32_t frame = (uint32_t)(a / PAGE_SIZE);
			if (is_used(frame)) {
				mark_free(frame);
				g_free_frames++;
			}
		}
	}
	g_search_start = 0;
}

uint32_t pmm_alloc_frame(void) {
	int flag = irq_save();
	for (uint32_t pass = 0; pass < 2; pass++) {
		uint32_t from = pass == 0 ? g_search_start : 0;
		uint32_t to   = pass == 0 ? FRAME_COUNT / 32 : g_search_start;
		for (uint32_t w = from; w < to; w++) {
			if (g_bitmap[w] == 0xFFFFFFFFu) continue;
			for (uint32_t b = 0; b < 32; b++) {
				if (!(g_bitmap[w] & (1u << b))) {
					g_bitmap[w] |= 1u << b;
					g_free_frames--;
					g_search_start = w;
					irq_restore(flag);
					return (w * 32 + b) * PAGE_SIZE;
				}
			}
		}
	}
	irq_restore(flag);
	return 0;
}

void pmm_free_frame(uint32_t address) {
	uint32_t frame = address / PAGE_SIZE;
	if (frame >= FRAME_COUNT) return;
	int flag = irq_save();
	if (is_used(frame)) {
		mark_free(frame);
		g_free_frames++;
		if ((frame >> 5) < g_search_start) g_search_start = frame >> 5;
	}
	irq_restore(flag);
}

/* Physically contiguous run of frames (window surfaces need one linear
 * buffer the compositor can read straight through the 1:1 mapping). */
uint32_t pmm_alloc_contiguous(uint32_t count) {
	if (count == 0) return 0;
	if (count == 1) return pmm_alloc_frame();
	int flag = irq_save();
	uint32_t run = 0, start = 0;
	for (uint32_t f = 0; f < FRAME_COUNT; f++) {
		if (is_used(f)) { run = 0; continue; }
		if (run == 0) start = f;
		if (++run == count) {
			for (uint32_t k = start; k < start + count; k++) mark_used(k);
			g_free_frames -= count;
			irq_restore(flag);
			return start * PAGE_SIZE;
		}
	}
	irq_restore(flag);
	return 0;
}

void pmm_free_contiguous(uint32_t address, uint32_t count) {
	for (uint32_t i = 0; i < count; i++) pmm_free_frame(address + i * PAGE_SIZE);
}

uint32_t pmm_total_bytes(void)      { return g_total_bytes; }
uint32_t pmm_free_bytes(void)       { return g_free_frames * PAGE_SIZE; }
uint32_t pmm_highest_address(void)  { return g_highest; }
