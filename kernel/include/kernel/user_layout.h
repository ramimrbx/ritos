#ifndef KERNEL_USER_LAYOUT_H
#define KERNEL_USER_LAYOUT_H

/*
 * Virtual address map of every user process (32-bit ports).
 *
 *   0x00000000 - 0x3FFFFFFF  kernel: physical memory mapped 1:1. Visible to
 *                            programs read-only, never writable by them.
 *   0x40000000 - 0x7FFFFFFF  program images (.rbx load addresses)
 *   0x80000000 - 0xAFFFFFFF  process heap, grown on demand (brk)
 *   0xBFE00000 - 0xBFEFFFFF  main thread stack (grows down from the top)
 *   0xBFF00000               per-process runtime page (system gate state)
 *   0xC0000000 and above     kernel-only device memory (framebuffer, ...)
 */

#define USER_SPACE_START     0x40000000u
#define USER_SPACE_END       0xC0000000u

#define USER_IMAGE_BASE      0x40000000u
#define USER_IMAGE_END       0x80000000u

#define USER_HEAP_BASE       0x80000000u
#define USER_HEAP_END        0xB0000000u

#define USER_STACK_SIZE      0x00100000u            /* 1 MiB */
#define USER_STACK_TOP       0xBFF00000u
#define USER_STACK_BOTTOM    (USER_STACK_TOP - USER_STACK_SIZE)

#define USER_RUNTIME_PAGE    0xBFF00000u

#define KERNEL_IDENTITY_END  0x40000000u

#endif
