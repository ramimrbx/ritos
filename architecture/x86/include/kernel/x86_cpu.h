/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef KERNEL_X86_CPU_H
#define KERNEL_X86_CPU_H

/* i386 processor structures: segment descriptors, the task-state segment,
 * the interrupt table and the register frame every interrupt entry builds
 * on the kernel stack. Only the x86 port includes this header. */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Segment selectors. The order matches the GDT built in
 * descriptor_tables.c; the low two bits of a user selector carry RPL 3. */
#define SEL_KERNEL_CODE 0x08
#define SEL_KERNEL_DATA 0x10
#define SEL_USER_CODE   (0x18 | 3)
#define SEL_USER_DATA   (0x20 | 3)
#define SEL_TSS         0x28

/* Interrupt vectors */
#define VECTOR_IRQ_BASE 32      /* PIC remapped above the CPU exceptions */
#define VECTOR_SYSCALL  0x80

/* What the common entry stub pushes, lowest address first. */
typedef struct interrupt_frame {
	uint32_t gs, fs, es, ds;
	uint32_t edi, esi, ebp, kernel_esp, ebx, edx, ecx, eax;   /* pusha */
	uint32_t vector, error_code;
	/* pushed by the CPU */
	uint32_t eip, cs, eflags;
	uint32_t user_esp, user_ss;   /* only valid when coming from ring 3 */
} interrupt_frame_t;

static inline int frame_from_user(const interrupt_frame_t* f) {
	return (f->cs & 3) == 3;
}

void descriptor_tables_init(void);
void tss_set_kernel_stack(uint32_t esp0);

void pic_init(void);
void pic_end_of_interrupt(int irq);
void pic_set_mask(int irq, int masked);

void pit_init(uint32_t frequency_hz);

/* Defined in interrupt_entry.s */
extern void* const interrupt_stub_table[];
void gdt_load(const void* pointer);
void tss_load(uint16_t selector);
void idt_load(const void* pointer);

static inline uint32_t read_cr2(void) {
	uint32_t v; __asm__ volatile("mov %%cr2, %0" : "=r"(v)); return v;
}
static inline uint32_t read_cr0(void) {
	uint32_t v; __asm__ volatile("mov %%cr0, %0" : "=r"(v)); return v;
}
static inline void write_cr0(uint32_t v) {
	__asm__ volatile("mov %0, %%cr0" : : "r"(v) : "memory");
}
static inline uint32_t read_cr3(void) {
	uint32_t v; __asm__ volatile("mov %%cr3, %0" : "=r"(v)); return v;
}
static inline void write_cr3(uint32_t v) {
	__asm__ volatile("mov %0, %%cr3" : : "r"(v) : "memory");
}
static inline uint32_t read_cr4(void) {
	uint32_t v; __asm__ volatile("mov %%cr4, %0" : "=r"(v)); return v;
}
static inline void write_cr4(uint32_t v) {
	__asm__ volatile("mov %0, %%cr4" : : "r"(v) : "memory");
}
static inline void invalidate_page(uint32_t address) {
	__asm__ volatile("invlpg (%0)" : : "r"(address) : "memory");
}

#ifdef __cplusplus
}
#endif

#endif
