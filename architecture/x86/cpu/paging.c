// SPDX-License-Identifier: GPL-2.0-only
#include <kernel/virtual_memory.h>
#include <kernel/physical_memory.h>
#include <kernel/user_layout.h>
#include <kernel/memory.h>
#include <kernel/x86_cpu.h>
#include <kernel/string.h>

/*
 * Two-level i386 paging.
 *
 * Kernel half: physical memory is mapped 1:1 with 4 MiB pages (the first
 * 4 MiB with small pages). It is supervisor-only: programs can neither
 * read nor write kernel memory, other programs' memory, window surfaces or
 * device memory. Everything they need comes through system calls, which
 * copy data in and out.
 *
 * User half: ordinary 4 KiB pages owned by the process, allocated from the
 * frame allocator and released when the process ends.
 */

#define PTE_PRESENT  0x001u
#define PTE_WRITE    0x002u
#define PTE_USER     0x004u
#define PDE_LARGE    0x080u
#define PTE_SHARED   0x200u   /* available bit: frame owned by the kernel */
#define FRAME_MASK   0xFFFFF000u

#define LARGE_PAGE   0x400000u
#define PDE_INDEX(a) ((a) >> 22)
#define PTE_INDEX(a) (((a) >> 12) & 0x3FF)

#define USER_PDE_FIRST PDE_INDEX(USER_SPACE_START)
#define USER_PDE_END   PDE_INDEX(USER_SPACE_END)

struct address_space {
	uint32_t* directory;        /* physical == virtual (identity map) */
};

static uint32_t g_kernel_directory[1024] __attribute__((aligned(4096)));
static uint32_t g_first_table[1024]      __attribute__((aligned(4096)));
static struct address_space g_kernel_space = { g_kernel_directory };
static struct address_space* g_active = &g_kernel_space;

void vm_init(uint32_t identity_top) {
	if (identity_top > KERNEL_IDENTITY_END) identity_top = KERNEL_IDENTITY_END;
	if (identity_top < LARGE_PAGE * 2) identity_top = LARGE_PAGE * 2;

	memset(g_kernel_directory, 0, sizeof(g_kernel_directory));

	/* First 4 MiB with small pages; page 0 kernel-only */
	for (uint32_t i = 0; i < 1024; i++) {
		uint32_t flags = PTE_PRESENT | PTE_WRITE;
		g_first_table[i] = (i * PAGE_SIZE) | flags;
	}
	g_kernel_directory[0] = (uint32_t)g_first_table | PTE_PRESENT | PTE_WRITE;

	/* The rest of RAM with large read-only-for-programs pages */
	uint32_t large_pages = (identity_top + LARGE_PAGE - 1) / LARGE_PAGE;
	for (uint32_t i = 1; i < large_pages && i < USER_PDE_FIRST; i++)
		g_kernel_directory[i] = (i * LARGE_PAGE) | PDE_LARGE | PTE_PRESENT | PTE_WRITE;

	write_cr4(read_cr4() | 0x10);                    /* PSE: 4 MiB pages   */
	write_cr3((uint32_t)g_kernel_directory);
	write_cr0((read_cr0() | 0x80000000u) & ~0x10000u);  /* PG on, WP off */
}

void vm_map_device(uint32_t physical, uint32_t size) {
	uint32_t start = physical & ~(LARGE_PAGE - 1);
	uint32_t end   = physical + size;
	if (end < physical) end = 0xFFFFFFFFu;            /* wrapped */
	for (uint32_t a = start; ; a += LARGE_PAGE) {
		uint32_t index = PDE_INDEX(a);
		if (index < USER_PDE_FIRST) break;           /* RAM: already mapped */
		if (index >= USER_PDE_FIRST && index < USER_PDE_END) break;
		g_kernel_directory[index] = a | PDE_LARGE | PTE_PRESENT | PTE_WRITE;
		invalidate_page(a);
		if (a + LARGE_PAGE >= end || a + LARGE_PAGE < a) break;
	}
}

/* Device registers: like vm_map_device but never cached */
void vm_map_mmio(uint32_t physical, uint32_t size) {
	uint32_t start = physical & ~(LARGE_PAGE - 1);
	uint32_t end   = physical + size;
	if (end < physical) end = 0xFFFFFFFFu;
	for (uint32_t a = start; ; a += LARGE_PAGE) {
		uint32_t index = PDE_INDEX(a);
		if (index < USER_PDE_FIRST) break;
		if (index >= USER_PDE_FIRST && index < USER_PDE_END) break;
		g_kernel_directory[index] = a | PDE_LARGE | PTE_PRESENT | PTE_WRITE |
		                            0x08u /* write-through */ | 0x10u /* cache off */;
		invalidate_page(a);
		if (a + LARGE_PAGE >= end || a + LARGE_PAGE < a) break;
	}
}

address_space_t* vm_kernel_space(void) { return &g_kernel_space; }
address_space_t* vm_active_space(void) { return g_active; }

static uint32_t* zeroed_frame(void) {
	uint32_t frame = pmm_alloc_frame();
	if (!frame) return 0;
	memset((void*)frame, 0, PAGE_SIZE);
	return (uint32_t*)frame;
}

address_space_t* vm_space_create(void) {
	struct address_space* s = (struct address_space*)kmalloc(sizeof(*s));
	if (!s) return 0;
	s->directory = zeroed_frame();
	if (!s->directory) { kfree(s); return 0; }
	/* Share the kernel half */
	for (uint32_t i = 0; i < 1024; i++)
		if (i < USER_PDE_FIRST || i >= USER_PDE_END)
			s->directory[i] = g_kernel_directory[i];
	return s;
}

void vm_space_activate(address_space_t* space) {
	if (!space) space = &g_kernel_space;
	if (space == g_active) return;
	g_active = space;
	write_cr3((uint32_t)space->directory);
}

void vm_space_destroy(address_space_t* space) {
	if (!space || space == &g_kernel_space) return;
	if (g_active == space) vm_space_activate(&g_kernel_space);
	for (uint32_t i = USER_PDE_FIRST; i < USER_PDE_END; i++) {
		uint32_t pde = space->directory[i];
		if (!(pde & PTE_PRESENT)) continue;
		uint32_t* table = (uint32_t*)(pde & FRAME_MASK);
		for (uint32_t j = 0; j < 1024; j++)
			if ((table[j] & PTE_PRESENT) && !(table[j] & PTE_SHARED))
				pmm_free_frame(table[j] & FRAME_MASK);
		pmm_free_frame((uint32_t)table);
	}
	pmm_free_frame((uint32_t)space->directory);
	kfree(space);
}

static uint32_t* table_for(struct address_space* s, uint32_t address, int create) {
	uint32_t* pde = &s->directory[PDE_INDEX(address)];
	if (!(*pde & PTE_PRESENT)) {
		if (!create) return 0;
		uint32_t* table = zeroed_frame();
		if (!table) return 0;
		*pde = (uint32_t)table | PTE_PRESENT | PTE_WRITE | PTE_USER;
	}
	return (uint32_t*)(*pde & FRAME_MASK);
}

int vm_is_user_range(uint32_t address, uint32_t size) {
	if (address < USER_SPACE_START) return 0;
	if (size > USER_SPACE_END - address) return 0;
	return 1;
}

int vm_map_user(address_space_t* space, uint32_t address, uint32_t size,
                int writable) {
	if (size == 0) return 1;
	if (!vm_is_user_range(address, size)) return 0;
	uint32_t start = address & FRAME_MASK;
	uint32_t end   = (address + size + PAGE_SIZE - 1) & FRAME_MASK;
	for (uint32_t a = start; a < end; a += PAGE_SIZE) {
		uint32_t* table = table_for(space, a, 1);
		if (!table) return 0;
		uint32_t* pte = &table[PTE_INDEX(a)];
		if (*pte & PTE_PRESENT) {
			if (writable) *pte |= PTE_WRITE;
			continue;
		}
		uint32_t* frame = zeroed_frame();
		if (!frame) return 0;
		*pte = (uint32_t)frame | PTE_PRESENT | PTE_USER | (writable ? PTE_WRITE : 0);
		if (space == g_active) invalidate_page(a);
	}
	return 1;
}

void vm_unmap_user(address_space_t* space, uint32_t address, uint32_t size) {
	if (!vm_is_user_range(address, size)) return;
	uint32_t start = (address + PAGE_SIZE - 1) & FRAME_MASK;
	uint32_t end   = (address + size) & FRAME_MASK;
	for (uint32_t a = start; a < end; a += PAGE_SIZE) {
		uint32_t* table = table_for(space, a, 0);
		if (!table) continue;
		uint32_t* pte = &table[PTE_INDEX(a)];
		if (*pte & PTE_PRESENT) {
			if (!(*pte & PTE_SHARED)) pmm_free_frame(*pte & FRAME_MASK);
			*pte = 0;
			if (space == g_active) invalidate_page(a);
		}
	}
}

int vm_map_shared(address_space_t* space, uint32_t address,
                  uint32_t physical, uint32_t size) {
	if (!vm_is_user_range(address, size)) return 0;
	for (uint32_t off = 0; off < size; off += PAGE_SIZE) {
		uint32_t a = (address & FRAME_MASK) + off;
		uint32_t* table = table_for(space, a, 1);
		if (!table) return 0;
		uint32_t* pte = &table[PTE_INDEX(a)];
		if ((*pte & PTE_PRESENT) && !(*pte & PTE_SHARED))
			pmm_free_frame(*pte & FRAME_MASK);
		*pte = ((physical & FRAME_MASK) + off) | PTE_PRESENT | PTE_USER |
		       PTE_WRITE | PTE_SHARED;
		if (space == g_active) invalidate_page(a);
	}
	return 1;
}

void vm_unmap_shared(address_space_t* space, uint32_t address, uint32_t size) {
	if (!vm_is_user_range(address, size)) return;
	for (uint32_t off = 0; off < size; off += PAGE_SIZE) {
		uint32_t a = (address & FRAME_MASK) + off;
		uint32_t* table = table_for(space, a, 0);
		if (!table) continue;
		uint32_t* pte = &table[PTE_INDEX(a)];
		if (*pte & PTE_SHARED) {
			*pte = 0;
			if (space == g_active) invalidate_page(a);
		}
	}
}

int vm_user_accessible(uint32_t address, uint32_t size, int write) {
	if (size == 0) return 1;
	if (address + size < address) return 0;
	uint32_t start = address & FRAME_MASK;
	uint32_t end   = address + size;
	for (uint32_t a = start; a < end; a += PAGE_SIZE) {
		uint32_t pde = g_active->directory[PDE_INDEX(a)];
		if ((pde & (PTE_PRESENT | PTE_USER)) != (PTE_PRESENT | PTE_USER)) return 0;
		uint32_t entry;
		if (pde & PDE_LARGE) {
			entry = pde;
		} else {
			entry = ((uint32_t*)(pde & FRAME_MASK))[PTE_INDEX(a)];
			if ((entry & (PTE_PRESENT | PTE_USER)) != (PTE_PRESENT | PTE_USER)) return 0;
		}
		if (write && !(entry & PTE_WRITE)) return 0;
		if (a + PAGE_SIZE < a) break;
	}
	return 1;
}
