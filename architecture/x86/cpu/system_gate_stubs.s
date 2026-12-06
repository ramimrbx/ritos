/*
 * System gate stubs. Programs call RitOS_API functions through a table
 * whose slots point here: stub N traps into the kernel with call number N
 * and a pointer to the caller's stack arguments. Every stub is exactly 16
 * bytes so the table can be built by address arithmetic.
 *
 * These pages are readable (and so executable) from user mode.
 */

.section .text
.align 16
.global system_gate_stubs
system_gate_stubs:
.set slot, 0
.rept 128
	.align 16
	pushl %ebx
	movl $slot, %eax
	leal 8(%esp), %ebx
	int $0x80
	popl %ebx
	ret
.set slot, slot + 1
.endr
.global system_gate_stubs_end
system_gate_stubs_end:

/* Programs whose entry function returns land here: exit(return value) */
.align 16
.global system_gate_exit
system_gate_exit:
	pushl %eax
	movl $0x100, %eax           /* SYSCALL_EXIT */
	movl %esp, %ebx
	int $0x80
1:	jmp 1b
