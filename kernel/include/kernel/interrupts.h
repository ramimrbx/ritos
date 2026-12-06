/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef KERNEL_INTERRUPTS_H
#define KERNEL_INTERRUPTS_H

/* Portable interrupt and timer interface. Each port implements it on top
 * of its own interrupt controller (x86: 8259 PIC + 8254 PIT). */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TIMER_HZ 1000           /* one tick per millisecond */

typedef void (*irq_handler_t)(void);

/* Install exception handlers, the interrupt controller and the timer.
 * Interrupts stay disabled until interrupts_enable(). */
void interrupts_init(void);
void interrupts_enable(void);
void interrupts_disable(void);

/* Disable interrupts and return whether they were on, for short critical
 * sections that may nest: flag = irq_save(); ... irq_restore(flag); */
int  irq_save(void);
void irq_restore(int was_enabled);

/* Route a hardware interrupt line to a handler and unmask it. */
void irq_install(int irq, irq_handler_t handler);

/* Time since boot */
uint64_t timer_ticks(void);
uint32_t timer_milliseconds(void);

/* Stop the CPU until the next interrupt arrives. */
void cpu_idle(void);

/* Fatal kernel error: shows a crash screen and halts. */
void kernel_panic(const char* title, const char* detail);

#ifdef __cplusplus
}
#endif

#endif
