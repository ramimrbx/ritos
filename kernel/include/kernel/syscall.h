/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef KERNEL_SYSCALL_H
#define KERNEL_SYSCALL_H

/*
 * The system gate: the only door from a program into the kernel.
 *
 * A program executes `int 0x80` with the call number in EAX and, in EBX,
 * a pointer to its arguments on its stack (up to 8 words). The result
 * comes back in EAX. The SDK runtime (sdk/runtime) builds the RitOS_API
 * table of small stubs that do exactly this, so programs simply call
 * functions.
 *
 * Numbers below SYSCALL_NATIVE_BASE are RitOS_API slot indexes. Numbers
 * from SYSCALL_NATIVE_BASE up are services for the runtime itself.
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SYSCALL_API_SLOTS     256
#define SYSCALL_NATIVE_BASE   0x100
#define SYSCALL_EXIT          (SYSCALL_NATIVE_BASE + 0)   /* (code)          */
#define SYSCALL_HEAP_END      (SYSCALL_NATIVE_BASE + 1)   /* (new_end) -> end */
#define SYSCALL_YIELD         (SYSCALL_NATIVE_BASE + 2)

#define SYSCALL_MAX_ARGUMENTS 8

/* Build the dispatch table from the kernel's RitOS_API implementation */
void syscall_init(const void* kernel_api);

/* Run one system call for the current process. */
uint32_t syscall_dispatch(uint32_t number, uint32_t argument_pointer);

#ifdef __cplusplus
}
#endif

#endif
