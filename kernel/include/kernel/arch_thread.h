/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef KERNEL_ARCH_THREAD_H
#define KERNEL_ARCH_THREAD_H

/* What the portable scheduler needs from a port to run threads. */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bytes needed to hold a thread's floating-point state */
#define ARCH_FPU_STATE_SIZE 512

/* Lay out a fresh kernel stack so that switching to it calls
 * entry(argument). Returns the initial saved stack pointer. */
uint32_t arch_thread_prepare_kernel(uint8_t* stack_top,
                                    void (*entry)(void*), void* argument);

/* Lay out a fresh kernel stack so that switching to it drops to user mode
 * at entry with the given user stack pointer. */
uint32_t arch_thread_prepare_user(uint8_t* stack_top, uint32_t entry,
                                  uint32_t user_stack);

void arch_context_switch(uint32_t* save_stack_pointer, uint32_t next_stack_pointer);

/* Stack the CPU switches to when an interrupt arrives in user mode */
void arch_set_kernel_stack(uint32_t stack_top);

void arch_fpu_init_state(void* area);
void arch_fpu_save(void* area);
void arch_fpu_restore(const void* area);

#ifdef __cplusplus
}
#endif

#endif
