// SPDX-License-Identifier: GPL-2.0-only
#include <kernel/arch_thread.h>
#include <kernel/x86_cpu.h>
#include <kernel/string.h>

/*
 * x86 side of threads: building the first stack frame of a new thread,
 * switching kernel stacks, and keeping each thread's x87 state its own.
 */

extern void context_switch(uint32_t* save_esp, uint32_t next_esp);
extern void thread_start_kernel(void);
extern void interrupt_return(void);

/* Registers context_switch pops, in pop order */
typedef struct {
	uint32_t edi, esi, ebx, ebp;
	uint32_t return_address;
} switch_frame_t;

uint32_t arch_thread_prepare_kernel(uint8_t* stack_top,
                                    void (*entry)(void*), void* argument) {
	uint32_t sp = ((uint32_t)stack_top) & ~15u;
	sp -= sizeof(switch_frame_t);
	switch_frame_t* sf = (switch_frame_t*)sp;
	sf->edi = 0;
	sf->esi = (uint32_t)argument;
	sf->ebx = (uint32_t)entry;
	sf->ebp = 0;
	sf->return_address = (uint32_t)thread_start_kernel;
	return sp;
}

uint32_t arch_thread_prepare_user(uint8_t* stack_top, uint32_t entry,
                                  uint32_t user_stack) {
	uint32_t sp = ((uint32_t)stack_top) & ~15u;

	/* The frame interrupt_return unwinds: iret into ring 3 */
	sp -= sizeof(interrupt_frame_t);
	interrupt_frame_t* f = (interrupt_frame_t*)sp;
	memset(f, 0, sizeof(*f));
	f->gs = f->fs = f->es = f->ds = SEL_USER_DATA;
	f->eip      = entry;
	f->cs       = SEL_USER_CODE;
	f->eflags   = 0x202;            /* interrupts on */
	f->user_esp = user_stack;
	f->user_ss  = SEL_USER_DATA;

	sp -= sizeof(switch_frame_t);
	switch_frame_t* sf = (switch_frame_t*)sp;
	memset(sf, 0, sizeof(*sf));
	sf->return_address = (uint32_t)interrupt_return;
	return sp;
}

void arch_context_switch(uint32_t* save_stack_pointer, uint32_t next_stack_pointer) {
	context_switch(save_stack_pointer, next_stack_pointer);
}

void arch_set_kernel_stack(uint32_t stack_top) {
	tss_set_kernel_stack(stack_top);
}

/* x87 state: fnsave/frstor (108 bytes) works on every i386-class CPU */
static uint8_t g_clean_fpu_state[108];
static int     g_clean_fpu_ready = 0;

void arch_fpu_init_state(void* area) {
	if (!g_clean_fpu_ready) {
		uint8_t current[108];
		__asm__ volatile("fnsave %0" : "=m"(current));   /* also resets */
		__asm__ volatile("fninit");
		__asm__ volatile("fnsave %0" : "=m"(g_clean_fpu_state));
		__asm__ volatile("frstor %0" : : "m"(current));
		g_clean_fpu_ready = 1;
	}
	memcpy(area, g_clean_fpu_state, sizeof(g_clean_fpu_state));
}

void arch_fpu_save(void* area) {
	__asm__ volatile("fnsave (%0)" : : "r"(area) : "memory");
}

void arch_fpu_restore(const void* area) {
	__asm__ volatile("frstor (%0)" : : "r"(area) : "memory");
}
