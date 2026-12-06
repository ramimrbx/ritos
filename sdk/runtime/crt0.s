/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * RitOS program start-up (part of the SDK runtime, linked into every
 * program).
 *
 * The kernel starts a program at ritos_entry. The runtime then builds the
 * program's API table (see runtime.c) out of the system call stubs below
 * and calls the program.
 *
 * Stub N enters the kernel with `int 0x80`, call number N in EAX and a
 * pointer to the caller's stack arguments in EBX; the kernel's answer
 * comes back in EAX. Every stub is exactly 16 bytes.
 */

.section .text
.global ritos_entry
ritos_entry:
	andl $-16, %esp
	call ritos_runtime_start
1:	jmp 1b

.align 16
.global ritos_syscall_stubs
ritos_syscall_stubs:
.set slot, 0
.rept 256
	.align 16
	pushl %ebx
	movl $slot, %eax
	leal 8(%esp), %ebx
	int $0x80
	popl %ebx
	ret
.set slot, slot + 1
.endr

/* uint32_t ritos_syscall(uint32_t number, const uint32_t* arguments) */
.align 16
.global ritos_syscall
ritos_syscall:
	pushl %ebx
	movl 8(%esp), %eax
	movl 12(%esp), %ebx
	int $0x80
	popl %ebx
	ret

.section .note.GNU-stack,"",@progbits
