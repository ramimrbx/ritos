#ifndef KERNEL_SYSCALL_H
#define KERNEL_SYSCALL_H

/*
 * The system gate: the only door from a program into the kernel.
 *
 * Programs keep using the RitOS_API table exactly as before. In a user
 * process that table is the "gate table": every entry is a tiny stub that
 * traps into the kernel with its own index, and the kernel runs the real
 * API function after checking the pointers it was given. A few entries
 * (memory allocation, the launch handler) are served inside the process
 * itself and never enter the kernel.
 *
 * Numbers below SYSCALL_NATIVE_BASE are RitOS_API slot indexes; the
 * argument pointer points at the caller's stack arguments. Numbers from
 * SYSCALL_NATIVE_BASE up are gate services.
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SYSCALL_API_SLOTS     128
#define SYSCALL_NATIVE_BASE   0x100
#define SYSCALL_EXIT          (SYSCALL_NATIVE_BASE + 0)   /* (code)          */
#define SYSCALL_HEAP_END      (SYSCALL_NATIVE_BASE + 1)   /* (new_end) -> end */
#define SYSCALL_YIELD         (SYSCALL_NATIVE_BASE + 2)

#define SYSCALL_MAX_ARGUMENTS 8

/* Build the kernel-side dispatch table and the gate table. */
void syscall_init(const void* kernel_api);

/* The RitOS_API table handed to user programs */
const void* syscall_gate_table(void);

/* Run one system call for the current process. */
uint32_t syscall_dispatch(uint32_t number, uint32_t argument_pointer);

/* Prepare the per-process runtime page (called with the new space active). */
void syscall_prepare_process_runtime(void);

#ifdef __cplusplus
}
#endif

#endif
