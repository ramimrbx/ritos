#include <kernel/x86_cpu.h>
#include <kernel/interrupts.h>
#include <kernel/scheduler.h>
#include <kernel/syscall.h>
#include <kernel/debug_log.h>
#include <kernel/framebuffer.h>
#include <kernel/terminal.h>
#include <kernel/string.h>
#include <kernel/input_output.h>

/*
 * Where every interrupt lands after interrupt_entry.s has saved the
 * registers: CPU exceptions, hardware interrupt lines and system calls.
 */

static irq_handler_t g_irq_handlers[16];
static volatile uint64_t g_ticks = 0;

static const char* const g_exception_names[32] = {
	"Divide by zero", "Debug", "Non-maskable interrupt", "Breakpoint",
	"Overflow", "Bound range exceeded", "Invalid instruction",
	"Device not available", "Double fault", "Coprocessor segment overrun",
	"Invalid TSS", "Segment not present", "Stack fault",
	"General protection fault", "Page fault", "Reserved",
	"Floating point error", "Alignment check", "Machine check",
	"SIMD floating point error", "Virtualization", "Control protection",
	"Reserved", "Reserved", "Reserved", "Reserved", "Reserved", "Reserved",
	"Reserved", "Reserved", "Security", "Reserved"
};

/* ── Crash screen ─────────────────────────────────────────────────────── */

static int  g_panic_line_y;
static void panic_line(const char* text, int font, uint32_t colour) {
	debug_log(text);
	debug_log("\n");
	if (fb_is_available()) {
		fb_draw_text(text, 80, g_panic_line_y, font, colour);
		g_panic_line_y += font == FB_FONT_H1 ? 64 : 28;
	} else {
		Terminal_writestring(g_sys_terminal, text);
		Terminal_writestring(g_sys_terminal, "\n");
	}
}

static void panic_begin(const char* title, const char* detail) {
	__asm__ volatile("cli");
	fb_target_reset();          /* draw on the screen, wherever we were */
	fb_clear_clip();
	debug_log("\n*** KERNEL PANIC ***\n");
	if (fb_is_available()) {
		fb_clear_back(0xFF1A2238u);
		g_panic_line_y = 80;
	} else {
		Terminal_clear(g_sys_terminal);
	}
	panic_line(":(", FB_FONT_H1, 0xFFFFFFFFu);
	panic_line("RitOS stopped to protect your data.", FB_FONT_H2, 0xFFFFFFFFu);
	g_panic_line_y += 12;
	panic_line(title, FB_FONT_BODY_BOLD, 0xFFFFD166u);
	if (detail && detail[0]) panic_line(detail, FB_FONT_BODY, 0xFFE0E6F0u);
}

static void panic_end(void) {
	g_panic_line_y += 12;
	panic_line("Restart the computer to continue.", FB_FONT_BODY, 0xFFB8C2D6u);
	if (fb_is_available()) fb_flush();
	for (;;) __asm__ volatile("cli; hlt");
}

void kernel_panic(const char* title, const char* detail) {
	panic_begin(title, detail);
	panic_end();
}

static void append(char* dst, const char* src) {
	while (*dst) dst++;
	while (*src) *dst++ = *src++;
	*dst = '\0';
}

static void register_pair(char* line, const char* name, uint32_t value) {
	char hex[11];
	format_hex(hex, value);
	append(line, name);
	append(line, hex);
	append(line, "   ");
}

static void panic_with_frame(const char* title, const interrupt_frame_t* f,
                             uint32_t fault_address) {
	panic_begin(title, "A fault happened inside the kernel itself.");
	char line[160];

	line[0] = '\0';
	register_pair(line, "EIP ", f->eip);
	register_pair(line, "ERR ", f->error_code);
	register_pair(line, "CR2 ", fault_address);
	register_pair(line, "EFL ", f->eflags);
	panic_line(line, FB_FONT_BODY, 0xFFE0E6F0u);

	line[0] = '\0';
	register_pair(line, "EAX ", f->eax);
	register_pair(line, "EBX ", f->ebx);
	register_pair(line, "ECX ", f->ecx);
	register_pair(line, "EDX ", f->edx);
	panic_line(line, FB_FONT_BODY, 0xFFE0E6F0u);

	line[0] = '\0';
	register_pair(line, "ESI ", f->esi);
	register_pair(line, "EDI ", f->edi);
	register_pair(line, "EBP ", f->ebp);
	register_pair(line, "ESP ", f->kernel_esp);
	panic_line(line, FB_FONT_BODY, 0xFFE0E6F0u);

	line[0] = '\0';
	append(line, "Thread: ");
	append(line, scheduler_current_name());
	panic_line(line, FB_FONT_BODY, 0xFFE0E6F0u);
	panic_end();
}

/* ── Exceptions ───────────────────────────────────────────────────────── */

static void handle_exception(interrupt_frame_t* f) {
	uint32_t vector  = f->vector;
	uint32_t address = vector == 14 ? read_cr2() : 0;
	const char* name = g_exception_names[vector & 31];

	/* A program (or the kernel on its behalf) touched the next page of
	 * its stack: map it and carry on */
	if (vector == 14 && scheduler_current_is_user() && process_grow_stack(address))
		return;

	if (frame_from_user(f)) {
		/* A program misbehaved: end it, keep the system running */
		process_fault_current(name, f->eip, address);
	}

	/* A memory fault inside the kernel while it serves a program comes
	 * from a bad pointer the program handed over: end the program rather
	 * than the whole system. */
	if ((vector == 14 || vector == 13) && scheduler_current_is_user()) {
		process_fault_current("Invalid memory passed to the system",
		                      f->eip, address);
	}

	panic_with_frame(name, f, address);
}

/* ── Hardware interrupts ──────────────────────────────────────────────── */

static void handle_irq(interrupt_frame_t* f) {
	int irq = (int)f->vector - VECTOR_IRQ_BASE;

	/* Spurious interrupts from the PIC: ignore without acknowledging */
	if (irq == 7 || irq == 15) {
		uint16_t isr_port = irq == 7 ? 0x20 : 0xA0;
		outb(isr_port, 0x0B);
		if ((inb(isr_port) & 0x80) == 0) {
			if (irq == 15) pic_end_of_interrupt(2);
			return;
		}
	}

	if (irq == 0) g_ticks++;
	if (g_irq_handlers[irq]) g_irq_handlers[irq]();
	pic_end_of_interrupt(irq);

	if (irq == 0) {
		/* Preempt only code that is safe to interrupt for a long time:
		 * user programs and the idle loop. */
		scheduler_tick(frame_from_user(f));
	}
}

void interrupt_dispatch(interrupt_frame_t* f) {
	if (f->vector < 32) {
		handle_exception(f);
	} else if (f->vector < 48) {
		handle_irq(f);
	} else if (f->vector == VECTOR_SYSCALL) {
		f->eax = syscall_dispatch(f->eax, f->ebx);
	}
}

/* ── Portable interface ───────────────────────────────────────────────── */

void interrupts_init(void) {
	descriptor_tables_init();
	pic_init();
	pit_init(TIMER_HZ);
	pic_set_mask(0, 0);
}

void interrupts_enable(void)  { __asm__ volatile("sti"); }
void interrupts_disable(void) { __asm__ volatile("cli"); }

int irq_save(void) {
	uint32_t flags;
	__asm__ volatile("pushf; pop %0; cli" : "=r"(flags) : : "memory");
	return (flags & 0x200) != 0;
}

void irq_restore(int was_enabled) {
	if (was_enabled) __asm__ volatile("sti" : : : "memory");
}

void irq_install(int irq, irq_handler_t handler) {
	if (irq < 0 || irq > 15) return;
	g_irq_handlers[irq] = handler;
	pic_set_mask(irq, handler == 0);
	if (irq >= 8) pic_set_mask(2, 0);
}

uint64_t timer_ticks(void) {
	int flag = irq_save();
	uint64_t t = g_ticks;
	irq_restore(flag);
	return t;
}

uint32_t timer_milliseconds(void) {
	/* TIMER_HZ is 1000: one tick is one millisecond. Reading the low
	 * word alone is atomic, no need to mask interrupts. */
	return (uint32_t)g_ticks;
}

void cpu_idle(void) {
	__asm__ volatile("sti; hlt");
}
