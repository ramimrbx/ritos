// SPDX-License-Identifier: GPL-2.0-only
#include <kernel/x86_cpu.h>
#include <kernel/string.h>

/*
 * Flat-model GDT: kernel and user code/data segments covering all 4 GiB
 * (protection comes from paging, not segmentation) plus one TSS, which the
 * CPU reads to find the kernel stack when an interrupt arrives in ring 3.
 */

typedef struct {
	uint16_t limit_low;
	uint16_t base_low;
	uint8_t  base_middle;
	uint8_t  access;
	uint8_t  granularity;
	uint8_t  base_high;
} __attribute__((packed)) gdt_entry_t;

typedef struct {
	uint16_t limit;
	uint32_t base;
} __attribute__((packed)) table_pointer_t;

typedef struct {
	uint32_t previous_task;
	uint32_t esp0, ss0;
	uint32_t esp1, ss1;
	uint32_t esp2, ss2;
	uint32_t cr3, eip, eflags;
	uint32_t eax, ecx, edx, ebx, esp, ebp, esi, edi;
	uint32_t es, cs, ss, ds, fs, gs;
	uint32_t ldt;
	uint16_t trap, io_map_base;
} __attribute__((packed)) tss_t;

typedef struct {
	uint16_t offset_low;
	uint16_t selector;
	uint8_t  zero;
	uint8_t  type_attributes;
	uint16_t offset_high;
} __attribute__((packed)) idt_entry_t;

static gdt_entry_t     g_gdt[6];
static tss_t           g_tss;
static idt_entry_t     g_idt[256];
static table_pointer_t g_gdt_pointer;
static table_pointer_t g_idt_pointer;

extern void interrupt_stub_syscall(void);

static void gdt_set(int index, uint32_t base, uint32_t limit,
                    uint8_t access, uint8_t flags) {
	gdt_entry_t* e  = &g_gdt[index];
	e->limit_low    = limit & 0xFFFF;
	e->base_low     = base & 0xFFFF;
	e->base_middle  = (base >> 16) & 0xFF;
	e->access       = access;
	e->granularity  = (uint8_t)(((limit >> 16) & 0x0F) | (flags & 0xF0));
	e->base_high    = (base >> 24) & 0xFF;
}

/* type: 0x8E = interrupt gate (interrupts off on entry), ring 0 only
 *       0xEE = interrupt gate callable from ring 3
 *       0xEF = trap gate callable from ring 3 (interrupts stay on) */
static void idt_set(int vector, void* handler, uint8_t type) {
	uint32_t a = (uint32_t)handler;
	g_idt[vector].offset_low      = a & 0xFFFF;
	g_idt[vector].selector        = SEL_KERNEL_CODE;
	g_idt[vector].zero            = 0;
	g_idt[vector].type_attributes = type;
	g_idt[vector].offset_high     = (a >> 16) & 0xFFFF;
}

void tss_set_kernel_stack(uint32_t esp0) {
	g_tss.esp0 = esp0;
}

void descriptor_tables_init(void) {
	gdt_set(0, 0, 0, 0, 0);                    /* null descriptor  */
	gdt_set(1, 0, 0xFFFFF, 0x9A, 0xC0);        /* kernel code      */
	gdt_set(2, 0, 0xFFFFF, 0x92, 0xC0);        /* kernel data      */
	gdt_set(3, 0, 0xFFFFF, 0xFA, 0xC0);        /* user code (DPL3) */
	gdt_set(4, 0, 0xFFFFF, 0xF2, 0xC0);        /* user data (DPL3) */

	memset(&g_tss, 0, sizeof(g_tss));
	g_tss.ss0 = SEL_KERNEL_DATA;
	g_tss.io_map_base = sizeof(tss_t);         /* no I/O bitmap: ring 3 gets no ports */
	gdt_set(5, (uint32_t)&g_tss, sizeof(tss_t) - 1, 0x89, 0x00);

	g_gdt_pointer.limit = sizeof(g_gdt) - 1;
	g_gdt_pointer.base  = (uint32_t)&g_gdt;
	gdt_load(&g_gdt_pointer);
	tss_load(SEL_TSS);

	memset(g_idt, 0, sizeof(g_idt));
	for (int v = 0; v < 48; v++)
		idt_set(v, interrupt_stub_table[v], 0x8E);
	/* Breakpoint may be raised deliberately by debug builds of programs */
	idt_set(3, interrupt_stub_table[3], 0xEE);
	/* System calls: trap gate so device interrupts keep arriving while
	 * the kernel works on a request */
	idt_set(VECTOR_SYSCALL, (void*)interrupt_stub_syscall, 0xEF);

	g_idt_pointer.limit = sizeof(g_idt) - 1;
	g_idt_pointer.base  = (uint32_t)&g_idt;
	idt_load(&g_idt_pointer);
}
