/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Low-level entry points for the x86 port: one small stub per interrupt
 * vector that normalises the stack (every vector gets an error code slot
 * and its own number), the common save/restore path shared by all of them,
 * descriptor-table loaders, and the kernel-stack context switch used by
 * the scheduler.
 */

.section .text

/* Exceptions where the CPU pushes no error code: push a zero so every
 * frame has the same layout. */
.macro STUB_NO_ERROR vector
	.align 16
interrupt_stub_\vector:
	pushl $0
	pushl $\vector
	jmp interrupt_common
.endm

/* Exceptions where the CPU already pushed an error code. */
.macro STUB_ERROR vector
	.align 16
interrupt_stub_\vector:
	pushl $\vector
	jmp interrupt_common
.endm

STUB_NO_ERROR 0
STUB_NO_ERROR 1
STUB_NO_ERROR 2
STUB_NO_ERROR 3
STUB_NO_ERROR 4
STUB_NO_ERROR 5
STUB_NO_ERROR 6
STUB_NO_ERROR 7
STUB_ERROR    8
STUB_NO_ERROR 9
STUB_ERROR    10
STUB_ERROR    11
STUB_ERROR    12
STUB_ERROR    13
STUB_ERROR    14
STUB_NO_ERROR 15
STUB_NO_ERROR 16
STUB_ERROR    17
STUB_NO_ERROR 18
STUB_NO_ERROR 19
STUB_NO_ERROR 20
STUB_ERROR    21
STUB_NO_ERROR 22
STUB_NO_ERROR 23
STUB_NO_ERROR 24
STUB_NO_ERROR 25
STUB_NO_ERROR 26
STUB_NO_ERROR 27
STUB_NO_ERROR 28
STUB_NO_ERROR 29
STUB_ERROR    30
STUB_NO_ERROR 31
/* Hardware interrupts (PIC remapped to 32..47) */
STUB_NO_ERROR 32
STUB_NO_ERROR 33
STUB_NO_ERROR 34
STUB_NO_ERROR 35
STUB_NO_ERROR 36
STUB_NO_ERROR 37
STUB_NO_ERROR 38
STUB_NO_ERROR 39
STUB_NO_ERROR 40
STUB_NO_ERROR 41
STUB_NO_ERROR 42
STUB_NO_ERROR 43
STUB_NO_ERROR 44
STUB_NO_ERROR 45
STUB_NO_ERROR 46
STUB_NO_ERROR 47
/* System calls from user programs */
STUB_NO_ERROR 128

.global interrupt_stub_syscall
.set interrupt_stub_syscall, interrupt_stub_128

/* Save every register, switch to kernel data segments, hand the frame to
 * C, then unwind and return to whatever was interrupted. */
interrupt_common:
	pusha
	pushl %ds
	pushl %es
	pushl %fs
	pushl %gs
	movw $0x10, %ax
	movw %ax, %ds
	movw %ax, %es
	movw %ax, %fs
	movw %ax, %gs
	cld
	pushl %esp                  /* interrupt_frame_t* */
	call interrupt_dispatch
	addl $4, %esp

/* A new user thread starts here too: its kernel stack is prepared so that
 * the switch "returns" into this label with a ready-made frame on top. */
.global interrupt_return
interrupt_return:
	popl %gs
	popl %fs
	popl %es
	popl %ds
	popa
	addl $8, %esp               /* vector + error code */
	iret

/* Table the C side uses to fill the IDT (vectors 0..47) */
.section .rodata
.align 4
.global interrupt_stub_table
interrupt_stub_table:
	.long interrupt_stub_0,  interrupt_stub_1,  interrupt_stub_2,  interrupt_stub_3
	.long interrupt_stub_4,  interrupt_stub_5,  interrupt_stub_6,  interrupt_stub_7
	.long interrupt_stub_8,  interrupt_stub_9,  interrupt_stub_10, interrupt_stub_11
	.long interrupt_stub_12, interrupt_stub_13, interrupt_stub_14, interrupt_stub_15
	.long interrupt_stub_16, interrupt_stub_17, interrupt_stub_18, interrupt_stub_19
	.long interrupt_stub_20, interrupt_stub_21, interrupt_stub_22, interrupt_stub_23
	.long interrupt_stub_24, interrupt_stub_25, interrupt_stub_26, interrupt_stub_27
	.long interrupt_stub_28, interrupt_stub_29, interrupt_stub_30, interrupt_stub_31
	.long interrupt_stub_32, interrupt_stub_33, interrupt_stub_34, interrupt_stub_35
	.long interrupt_stub_36, interrupt_stub_37, interrupt_stub_38, interrupt_stub_39
	.long interrupt_stub_40, interrupt_stub_41, interrupt_stub_42, interrupt_stub_43
	.long interrupt_stub_44, interrupt_stub_45, interrupt_stub_46, interrupt_stub_47

.section .text

/* void gdt_load(const void* pointer) */
.global gdt_load
gdt_load:
	movl 4(%esp), %eax
	lgdt (%eax)
	movw $0x10, %ax
	movw %ax, %ds
	movw %ax, %es
	movw %ax, %fs
	movw %ax, %gs
	movw %ax, %ss
	ljmp $0x08, $1f
1:	ret

/* void tss_load(uint16_t selector) */
.global tss_load
tss_load:
	movw 4(%esp), %ax
	ltr %ax
	ret

/* void idt_load(const void* pointer) */
.global idt_load
idt_load:
	movl 4(%esp), %eax
	lidt (%eax)
	ret

/*
 * void context_switch(uint32_t* save_esp, uint32_t next_esp)
 *
 * Saves the callee-saved registers of the current thread on its own kernel
 * stack, records the stack pointer, then adopts the next thread's stack and
 * restores its registers. The "ret" lands wherever that thread last called
 * context_switch, or in its start routine if it never ran.
 */
.global context_switch
context_switch:
	pushl %ebp
	pushl %ebx
	pushl %esi
	pushl %edi
	movl 20(%esp), %eax
	movl %esp, (%eax)
	movl 24(%esp), %esp
	popl %edi
	popl %esi
	popl %ebx
	popl %ebp
	ret

/* First code a new kernel thread runs: %ebx = function, %esi = argument */
.global thread_start_kernel
thread_start_kernel:
	sti
	pushl %esi
	call *%ebx
	addl $4, %esp
	call thread_exit
1:	hlt
	jmp 1b

.section .note.GNU-stack,"",@progbits
