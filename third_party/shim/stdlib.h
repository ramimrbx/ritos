/* SPDX-License-Identifier: GPL-2.0-only */
/* Memory functions third-party code expects from <stdlib.h>; the SDK's
 * runtime provides them. */
#ifndef RITOS_SHIM_STDLIB_H
#define RITOS_SHIM_STDLIB_H
#include <stddef.h>
void* malloc(size_t size);
void* calloc(size_t count, size_t size);
void* realloc(void* pointer, size_t size);
void  free(void* pointer);
static inline int abs(int v) { return v < 0 ? -v : v; }
#endif
