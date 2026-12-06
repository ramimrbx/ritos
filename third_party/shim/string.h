/* SPDX-License-Identifier: GPL-2.0-only */
/* The few C library string functions third-party code uses; the SDK's
 * libc provides them. */
#ifndef RITOS_SHIM_STRING_H
#define RITOS_SHIM_STRING_H
#include <stddef.h>
void*  memcpy(void* dst, const void* src, size_t n);
void*  memmove(void* dst, const void* src, size_t n);
void*  memset(void* dst, int value, size_t n);
int    memcmp(const void* a, const void* b, size_t n);
size_t strlen(const char* s);
#endif
