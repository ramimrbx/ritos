#include <kernel/x86_cpu.h>
#include <kernel/input_output.h>

/*
 * The two cascaded 8259 PICs. Out of reset they deliver IRQ 0-7 on vectors
 * 8-15, which collide with CPU exceptions, so they are remapped to start at
 * VECTOR_IRQ_BASE. Every line starts masked; drivers unmask their own line
 * through irq_install().
 */

#define PIC1_COMMAND 0x20
#define PIC1_DATA    0x21
#define PIC2_COMMAND 0xA0
#define PIC2_DATA    0xA1
#define PIC_EOI      0x20

static void io_wait(void) { outb(0x80, 0); }

void pic_init(void) {
	outb(PIC1_COMMAND, 0x11); io_wait();          /* ICW1: init + ICW4 */
	outb(PIC2_COMMAND, 0x11); io_wait();
	outb(PIC1_DATA, VECTOR_IRQ_BASE);     io_wait();   /* ICW2: offsets */
	outb(PIC2_DATA, VECTOR_IRQ_BASE + 8); io_wait();
	outb(PIC1_DATA, 0x04); io_wait();             /* ICW3: slave on IRQ2 */
	outb(PIC2_DATA, 0x02); io_wait();
	outb(PIC1_DATA, 0x01); io_wait();             /* ICW4: 8086 mode */
	outb(PIC2_DATA, 0x01); io_wait();

	outb(PIC1_DATA, 0xFB);   /* all masked except the cascade line */
	outb(PIC2_DATA, 0xFF);
}

void pic_set_mask(int irq, int masked) {
	uint16_t port = irq < 8 ? PIC1_DATA : PIC2_DATA;
	uint8_t  bit  = (uint8_t)(1u << (irq & 7));
	uint8_t  v    = inb(port);
	outb(port, masked ? (v | bit) : (v & ~bit));
}

void pic_end_of_interrupt(int irq) {
	if (irq >= 8) outb(PIC2_COMMAND, PIC_EOI);
	outb(PIC1_COMMAND, PIC_EOI);
}

/* 8254 channel 0 in rate-generator mode drives IRQ 0 */
void pit_init(uint32_t frequency_hz) {
	uint32_t divisor = 1193182u / frequency_hz;
	outb(0x43, 0x34);
	outb(0x40, divisor & 0xFF);
	outb(0x40, (divisor >> 8) & 0xFF);
}
