// SPDX-License-Identifier: GPL-2.0-only
/* C++ support for SDK programs: new/delete use the program's heap */
#include <ritos.h>

void* operator new(size_t size)   { return malloc(size); }
void* operator new[](size_t size) { return malloc(size); }
void  operator delete(void* p) noexcept   { free(p); }
void  operator delete[](void* p) noexcept { free(p); }
void  operator delete(void* p, size_t) noexcept   { free(p); }
void  operator delete[](void* p, size_t) noexcept { free(p); }
extern "C" void __cxa_pure_virtual() { rt_exit(1); }
