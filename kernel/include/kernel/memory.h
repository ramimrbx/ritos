/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef KERNEL_MEMORY_H
#define KERNEL_MEMORY_H

#include "types.h"

#ifdef __cplusplus
extern "C" {
#endif

void heap_init(void);
void* kmalloc(size_t size);
void kfree(void* ptr);
size_t get_heap_usage(void);

void      heap_set_limit(size_t bytes);
uintptr_t heap_region_start(void);
uintptr_t heap_region_end(void);

#ifdef __cplusplus
}
#endif

#endif
