/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef KERNEL_VIRTUAL_MEMORY_H
#define KERNEL_VIRTUAL_MEMORY_H

/* Address spaces. The kernel half (see user_layout.h) is identical in every
 * space; each process owns its user half. Implemented per port. */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct address_space address_space_t;

/* Build the kernel mapping and switch paging on. identity_top is the end
 * of physical memory to map 1:1 (capped at KERNEL_IDENTITY_END). */
void vm_init(uint32_t identity_top);

/* Map device memory (e.g. a framebuffer) kernel-only in every space. */
void vm_map_device(uint32_t physical, uint32_t size);

/* Map device registers (identity, kernel only, uncached) */
void vm_map_mmio(uint32_t physical, uint32_t size);

address_space_t* vm_kernel_space(void);
address_space_t* vm_active_space(void);
address_space_t* vm_space_create(void);
void             vm_space_destroy(address_space_t* space);
void             vm_space_activate(address_space_t* space);

/* Back [address, address+size) with fresh zeroed frames, user-accessible.
 * Pages already mapped are left as they are. Returns 1 on success. */
int  vm_map_user(address_space_t* space, uint32_t address, uint32_t size,
                 int writable);

/* Map frames the kernel owns (e.g. a window surface) into a user space.
 * They are never freed with the space; the owner releases them. */
int  vm_map_shared(address_space_t* space, uint32_t address,
                   uint32_t physical, uint32_t size);
void vm_unmap_shared(address_space_t* space, uint32_t address, uint32_t size);

/* Release user pages in [address, address+size). */
void vm_unmap_user(address_space_t* space, uint32_t address, uint32_t size);

/* Is [address, address+size) entirely inside the user half? */
int  vm_is_user_range(uint32_t address, uint32_t size);

/* Is every page of [address, address+size) mapped for user access in the
 * active space (writable if asked)? Used to vet pointers from programs. */
int  vm_user_accessible(uint32_t address, uint32_t size, int write);

#ifdef __cplusplus
}
#endif

#endif
