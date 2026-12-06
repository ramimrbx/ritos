// SPDX-License-Identifier: GPL-2.0-only
#include <kernel/scheduler.h>
#include <kernel/file_dialog.h>
#include <kernel/net.h>
#include <kernel/arch_thread.h>
#include <kernel/interrupts.h>
#include <kernel/virtual_memory.h>
#include <kernel/physical_memory.h>
#include <kernel/user_layout.h>
#include <kernel/syscall.h>
#include <kernel/memory.h>
#include <kernel/debug_log.h>
#include <kernel/string.h>

#define KERNEL_STACK_SIZE  16384u

typedef struct process {
	int              pid;
	char             name[THREAD_NAME_MAX];
	address_space_t* space;
	uint32_t         heap_end;
	int              alive;
	int              threads;        /* threads not yet reaped */
	char             program[64];    /* path of the .rbx it runs       */
	char             argument[256];  /* what it was asked to open       */
	int              paint_window;   /* drawing target (0 = none)      */
	int              paint_control;  /* canvas control inside it        */
	int              paint_origin_x, paint_origin_y;
	volatile int     event_signal;   /* events waiting for the process */
	struct process*  next;
} process_t;

typedef struct thread {
	int             id;
	char            name[THREAD_NAME_MAX];
	thread_state_t  state;
	uint32_t        saved_sp;
	uint8_t*        stack;           /* kernel stack (null: boot stack) */
	process_t*      process;         /* null: kernel thread             */
	uint32_t        wake_ms;         /* 0: no timeout                   */
	int             woke_by_input;
	uint8_t*        fpu_state;       /* 16-byte aligned inside fpu_raw  */
	uint8_t         fpu_raw[ARCH_FPU_STATE_SIZE + 16];
	struct thread*  next;            /* ring of all live threads        */
	struct thread*  next_zombie;
} thread_t;

static thread_t*  g_current   = 0;
static thread_t*  g_idle      = 0;
static thread_t*  g_zombies   = 0;
static process_t* g_processes = 0;
static int        g_next_thread_id = 1;
static int        g_next_pid       = 1;
static uint32_t   g_slice_left     = TIME_SLICE_MS;
static volatile int g_input_pending = 0;

/* Idle accounting over one-second windows */
static uint32_t g_window_ticks = 0, g_window_idle = 0;
static uint32_t g_idle_permille = 0;

static void copy_name(char* dst, const char* src) {
	int i = 0;
	while (src && src[i] && i < THREAD_NAME_MAX - 1) { dst[i] = src[i]; i++; }
	dst[i] = '\0';
}

static int time_reached(uint32_t now, uint32_t when) {
	return (int32_t)(now - when) >= 0;
}

static thread_t* thread_alloc(const char* name) {
	thread_t* t = (thread_t*)kmalloc(sizeof(thread_t));
	if (!t) return 0;
	memset(t, 0, sizeof(*t));
	t->id = g_next_thread_id++;
	copy_name(t->name, name);
	t->fpu_state = (uint8_t*)(((uint32_t)t->fpu_raw + 15) & ~15u);
	arch_fpu_init_state(t->fpu_state);
	return t;
}

/* Insert into the ring right after the current thread */
static void ring_insert(thread_t* t) {
	if (!g_current) { t->next = t; return; }
	t->next = g_current->next;
	g_current->next = t;
}

static void ring_remove(thread_t* t) {
	thread_t* p = t;
	while (p->next != t) p = p->next;
	p->next = t->next;
}

/* Free threads (and processes) that finished. Never touches the running
 * thread, whose stack is still in use. */
static void reap_zombies(void) {
	thread_t* list = g_zombies;
	g_zombies = 0;
	while (list) {
		thread_t* t = list;
		list = list->next_zombie;
		if (t == g_current) {            /* not yet: try again later */
			t->next_zombie = g_zombies;
			g_zombies = t;
			continue;
		}
		process_t* p = t->process;
		if (t->stack) kfree(t->stack);
		kfree(t);
		if (p && --p->threads == 0) {
			process_t** link = &g_processes;
			while (*link && *link != p) link = &(*link)->next;
			if (*link) *link = p->next;
			vm_space_destroy(p->space);
			kfree(p);
		}
	}
}

static void switch_to(thread_t* next) {
	thread_t* prev = g_current;
	if (next == prev) {
		if (prev->state == THREAD_READY) prev->state = THREAD_RUNNING;
		return;
	}
	if (prev->state == THREAD_RUNNING) prev->state = THREAD_READY;
	if (prev->state != THREAD_DEAD) arch_fpu_save(prev->fpu_state);

	g_current = next;
	next->state = THREAD_RUNNING;
	g_slice_left = TIME_SLICE_MS;
	vm_space_activate(next->process ? next->process->space : vm_kernel_space());
	if (next->stack) arch_set_kernel_stack((uint32_t)(next->stack + KERNEL_STACK_SIZE));
	arch_fpu_restore(next->fpu_state);

	arch_context_switch(&prev->saved_sp, next->saved_sp);

	/* Running as prev again */
	reap_zombies();
}

/* Choose the next runnable thread after the current one; idle if none. */
static void schedule(void) {
	int flag = irq_save();
	thread_t* start = g_current->next;
	thread_t* t = start;
	thread_t* pick = 0;
	do {
		if (t != g_idle && (t->state == THREAD_READY ||
		    (t == g_current && t->state == THREAD_RUNNING))) {
			pick = t;
			break;
		}
		t = t->next;
	} while (t != start);
	if (!pick) pick = g_idle;
	switch_to(pick);
	irq_restore(flag);
}

static void idle_loop(void* unused) {
	(void)unused;
	for (;;) cpu_idle();
}

void scheduler_init(void) {
	thread_t* boot = thread_alloc("kernel");
	boot->state = THREAD_RUNNING;
	g_current = boot;
	boot->next = boot;

	g_idle = thread_alloc("idle");
	g_idle->stack = (uint8_t*)kmalloc(KERNEL_STACK_SIZE);
	g_idle->saved_sp = arch_thread_prepare_kernel(g_idle->stack + KERNEL_STACK_SIZE,
	                                              idle_loop, 0);
	g_idle->state = THREAD_READY;
	ring_insert(g_idle);
}

int thread_create_kernel(const char* name, void (*entry)(void*), void* argument) {
	thread_t* t = thread_alloc(name);
	if (!t) return -1;
	t->stack = (uint8_t*)kmalloc(KERNEL_STACK_SIZE);
	if (!t->stack) { kfree(t); return -1; }
	t->saved_sp = arch_thread_prepare_kernel(t->stack + KERNEL_STACK_SIZE, entry, argument);
	int flag = irq_save();
	t->state = THREAD_READY;
	ring_insert(t);
	irq_restore(flag);
	return t->id;
}

/* Implemented by the program loader (rit/system.cpp): validates the .rbx
 * and copies it into the active address space. Returns the entry point. */
extern uint32_t program_load_image(const char* path, int expected_type);

int process_spawn(const char* path_argument, const char* argument) {
	/* The path may live in the calling program's memory, which is out of
	 * reach once the new address space is active: keep a copy */
	char path[64];
	{
		int i = 0;
		while (path_argument[i] && i < (int)sizeof(path) - 1) { path[i] = path_argument[i]; i++; }
		path[i] = '\0';
	}
	process_t* p = (process_t*)kmalloc(sizeof(process_t));
	if (!p) return -1;
	memset(p, 0, sizeof(*p));
	p->space = vm_space_create();
	if (!p->space) { kfree(p); return -1; }
	const char* base = path;
	for (const char* c = path; *c; c++) if (*c == '/') base = c + 1;
	copy_name(p->name, base);
	{
		int i = 0;
		while (path[i] && i < (int)sizeof(p->program) - 1) { p->program[i] = path[i]; i++; }
		p->program[i] = '\0';
		i = 0;
		if (argument) while (argument[i] && i < (int)sizeof(p->argument) - 1) { p->argument[i] = argument[i]; i++; }
		p->argument[i] = '\0';
	}
	p->heap_end = USER_HEAP_BASE;

	thread_t* t = thread_alloc(p->name);
	uint8_t* stack = t ? (uint8_t*)kmalloc(KERNEL_STACK_SIZE) : 0;
	if (!t || !stack) {
		if (t) kfree(t);
		vm_space_destroy(p->space);
		kfree(p);
		return -1;
	}

	/* Build the new address space while it is active */
	int flag = irq_save();
	address_space_t* previous = vm_active_space();
	vm_space_activate(p->space);

	uint32_t entry = 0;
	/* Only the top of the stack is mapped now; the rest arrives page by
	 * page as the program grows into it (process_grow_stack) */
	int ok = vm_map_user(p->space, USER_STACK_TOP - USER_STACK_INITIAL, USER_STACK_INITIAL, 1);
	if (ok) entry = program_load_image(path, 2 /* RBX_TYPE_PROGRAM */);
	uint32_t user_sp = USER_STACK_TOP;
	if (entry) {
		/* The program's own runtime (SDK crt0) sets everything up and
		 * never returns; the frame only keeps the stack aligned */
		user_sp -= 16;
		uint32_t* frame = (uint32_t*)user_sp;
		frame[0] = 0;
		frame[1] = 0;
		frame[2] = 0;
		frame[3] = 0;
	}
	vm_space_activate(previous);
	irq_restore(flag);

	if (!entry) {
		debug_log("spawn: cannot load ");
		debug_log(path);
		debug_log("\n");
		kfree(stack);
		kfree(t);
		vm_space_destroy(p->space);
		kfree(p);
		return -1;
	}

	t->stack    = stack;
	t->process  = p;
	t->saved_sp = arch_thread_prepare_user(stack + KERNEL_STACK_SIZE, entry, user_sp);
	p->threads  = 1;
	p->alive    = 1;

	flag = irq_save();
	p->pid  = g_next_pid++;
	p->next = g_processes;
	g_processes = p;
	t->state = THREAD_READY;
	ring_insert(t);
	irq_restore(flag);

	debug_log("process ");
	debug_log_decimal((uint32_t)p->pid);
	debug_log(" started: ");
	debug_log(p->name);
	debug_log("\n");
	return p->pid;
}

int process_is_alive(int pid) {
	int flag = irq_save();
	int alive = 0;
	for (process_t* p = g_processes; p; p = p->next)
		if (p->pid == pid && p->alive) { alive = 1; break; }
	irq_restore(flag);
	return alive;
}

int process_count(void) {
	int flag = irq_save();
	int n = 0;
	for (process_t* p = g_processes; p; p = p->next) if (p->alive) n++;
	irq_restore(flag);
	return n;
}

void scheduler_tick(int preemptible) {
	if (!g_current) return;
	uint32_t now = timer_milliseconds();

	/* Statistics */
	g_window_ticks++;
	if (g_current == g_idle) g_window_idle++;
	if (g_window_ticks >= 1000) {
		g_idle_permille = g_window_idle * 1000u / g_window_ticks;
		g_window_ticks = g_window_idle = 0;
	}

	/* Wake sleepers whose time has come */
	int woke = 0;
	thread_t* t = g_current;
	do {
		if ((t->state == THREAD_SLEEPING || t->state == THREAD_WAITING_INPUT ||
		     t->state == THREAD_WAITING_EVENT) &&
		    t->wake_ms && time_reached(now, t->wake_ms)) {
			t->state = THREAD_READY;
			t->woke_by_input = 0;
			woke = 1;
		}
		t = t->next;
	} while (t != g_current);

	if (g_current == g_idle) {
		if (woke || g_idle->next != g_idle) schedule();
		return;
	}
	if (g_slice_left) g_slice_left--;
	if (preemptible && g_slice_left == 0) schedule();
}

void scheduler_yield(void) {
	schedule();
}

void scheduler_sleep_ms(uint32_t milliseconds) {
	if (milliseconds == 0) { schedule(); return; }
	int flag = irq_save();
	g_current->wake_ms = timer_milliseconds() + milliseconds;
	if (g_current->wake_ms == 0) g_current->wake_ms = 1;
	g_current->state = THREAD_SLEEPING;
	schedule();
	irq_restore(flag);
}

int scheduler_wait_input(uint32_t timeout_ms) {
	int flag = irq_save();
	if (g_input_pending) {
		g_input_pending = 0;
		irq_restore(flag);
		return 1;
	}
	g_current->woke_by_input = 0;
	g_current->wake_ms = 0;
	if (timeout_ms) {
		g_current->wake_ms = timer_milliseconds() + timeout_ms;
		if (g_current->wake_ms == 0) g_current->wake_ms = 1;
	}
	g_current->state = THREAD_WAITING_INPUT;
	schedule();
	int by_input = g_current->woke_by_input;
	g_input_pending = 0;
	irq_restore(flag);
	return by_input;
}

void scheduler_notify_input(void) {
	g_input_pending = 1;
	if (!g_current) return;
	thread_t* t = g_current;
	do {
		if (t->state == THREAD_WAITING_INPUT) {
			t->state = THREAD_READY;
			t->woke_by_input = 1;
		}
		t = t->next;
	} while (t != g_current);
}

/* Remove the current thread for good and run something else */
static void retire_current(void) __attribute__((noreturn));
static void retire_current(void) {
	interrupts_disable();
	thread_t* me = g_current;
	me->state = THREAD_DEAD;
	ring_remove(me);
	me->next_zombie = g_zombies;
	g_zombies = me;
	/* the ring no longer contains me: start the search from a live thread */
	thread_t* pick = 0;
	thread_t* t = me->next;
	thread_t* start = t;
	do {
		if (t != g_idle && t->state == THREAD_READY) { pick = t; break; }
		t = t->next;
	} while (t != start);
	switch_to(pick ? pick : g_idle);
	for (;;) cpu_idle();   /* never reached */
}

void thread_exit(void) {
	retire_current();
}

/* The window server releases the windows of a process that ends */
extern void window_server_process_exited(int pid);

static void end_process(process_t* p) {
	p->alive = 0;
	window_server_process_exited(p->pid);
	file_dialog_process_exited(p->pid);
	net_process_exited(p->pid);
	/* Any other thread of the process stops too */
	thread_t* t = g_current->next;
	while (t != g_current) {
		thread_t* n = t->next;
		if (t->process == p && t->state != THREAD_DEAD) {
			t->state = THREAD_DEAD;
			ring_remove(t);
			t->next_zombie = g_zombies;
			g_zombies = t;
		}
		t = n;
	}
}

void process_exit_current(int code) {
	interrupts_disable();
	process_t* p = g_current->process;
	if (p) {
		debug_log("process ");
		debug_log_decimal((uint32_t)p->pid);
		debug_log(" (");
		debug_log(p->name);
		debug_log(") exited with code ");
		debug_log_decimal((uint32_t)code);
		debug_log("\n");
		end_process(p);
	}
	retire_current();
}

void process_fault_current(const char* reason, uint32_t instruction,
                           uint32_t address) {
	interrupts_disable();
	process_t* p = g_current->process;
	if (!p) kernel_panic(reason, "A kernel thread faulted.");
	debug_log("process ");
	debug_log_decimal((uint32_t)p->pid);
	debug_log(" (");
	debug_log(p->name);
	debug_log(") stopped: ");
	debug_log(reason);
	debug_log(" at ");
	debug_log_hex(instruction);
	debug_log(" address ");
	debug_log_hex(address);
	debug_log("\n");
	end_process(p);
	retire_current();
}

int scheduler_current_is_user(void) {
	return g_current && g_current->process != 0;
}

int scheduler_current_pid(void) {
	return (g_current && g_current->process) ? g_current->process->pid : 0;
}

const char* scheduler_current_name(void) {
	return g_current ? g_current->name : "boot";
}

uint32_t process_set_heap_end(uint32_t new_end) {
	process_t* p = g_current ? g_current->process : 0;
	if (!p) return 0;
	if (new_end < USER_HEAP_BASE || new_end > USER_HEAP_END) return p->heap_end;
	new_end = (new_end + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
	if (new_end > p->heap_end) {
		if (!vm_map_user(p->space, p->heap_end, new_end - p->heap_end, 1)) {
			/* Out of memory: release whatever was partly mapped */
			vm_unmap_user(p->space, p->heap_end, new_end - p->heap_end);
			return p->heap_end;
		}
	} else if (new_end < p->heap_end) {
		vm_unmap_user(p->space, new_end, p->heap_end - new_end);
	}
	p->heap_end = new_end;
	return p->heap_end;
}

uint32_t scheduler_idle_permille(void) {
	return g_idle_permille;
}

/* ── Per-process event signalling and drawing target ─────────────────── */

static process_t* find_process(int pid) {
	for (process_t* p = g_processes; p; p = p->next)
		if (p->pid == pid) return p;
	return 0;
}

int scheduler_wait_event(uint32_t timeout_ms) {
	process_t* p = g_current ? g_current->process : 0;
	if (!p) return 0;
	int flag = irq_save();
	if (p->event_signal) {
		p->event_signal = 0;
		irq_restore(flag);
		return 1;
	}
	g_current->wake_ms = 0;
	if (timeout_ms) {
		g_current->wake_ms = timer_milliseconds() + timeout_ms;
		if (g_current->wake_ms == 0) g_current->wake_ms = 1;
	}
	g_current->state = THREAD_WAITING_EVENT;
	schedule();
	int got = p->event_signal;
	p->event_signal = 0;
	irq_restore(flag);
	return got;
}

void scheduler_signal_process(int pid) {
	int flag = irq_save();
	process_t* p = find_process(pid);
	if (p && p->alive) {
		p->event_signal = 1;
		thread_t* t = g_current;
		do {
			if (t->process == p && t->state == THREAD_WAITING_EVENT)
				t->state = THREAD_READY;
			t = t->next;
		} while (t != g_current);
	}
	irq_restore(flag);
}

void process_set_paint_control(int control) {
	process_t* p = g_current ? g_current->process : 0;
	if (p) p->paint_control = control;
}

int process_get_paint_control(void) {
	process_t* p = g_current ? g_current->process : 0;
	return p ? p->paint_control : 0;
}

void process_set_paint_target(int window, int origin_x, int origin_y) {
	process_t* p = g_current ? g_current->process : 0;
	if (!p) return;
	p->paint_control = 0;
	p->paint_window = window;
	p->paint_origin_x = origin_x;
	p->paint_origin_y = origin_y;
}

int process_get_paint_target(int* origin_x, int* origin_y) {
	process_t* p = g_current ? g_current->process : 0;
	if (!p) return 0;
	if (origin_x) *origin_x = p->paint_origin_x;
	if (origin_y) *origin_y = p->paint_origin_y;
	return p->paint_window;
}

int process_program_path(int pid, char* out, int max) {
	if (max <= 0) return 0;
	int flag = irq_save();
	process_t* p = find_process(pid);
	int n = 0;
	if (p) while (p->program[n] && n < max - 1) { out[n] = p->program[n]; n++; }
	out[n] = '\0';
	irq_restore(flag);
	return p != 0;
}

int process_find_by_program(const char* path) {
	int flag = irq_save();
	int pid = -1;
	for (process_t* p = g_processes; p; p = p->next) {
		if (!p->alive) continue;
		int i = 0;
		while (path[i] && p->program[i] == path[i]) i++;
		if (path[i] == '\0' && p->program[i] == '\0') { pid = p->pid; break; }
	}
	irq_restore(flag);
	return pid;
}

address_space_t* process_address_space(int pid) {
	process_t* p = find_process(pid);
	return (p && p->alive) ? p->space : 0;
}

int process_grow_stack(uint32_t address) {
	process_t* p = g_current ? g_current->process : 0;
	if (!p || address < USER_STACK_BOTTOM || address >= USER_STACK_TOP) return 0;
	return vm_map_user(p->space, address & ~(PAGE_SIZE - 1), PAGE_SIZE, 1);
}

/* End another program (Task Manager, a window that stopped answering) */
int process_terminate(int pid) {
	if (g_current && g_current->process && g_current->process->pid == pid)
		process_exit_current(1);
	int flag = irq_save();
	process_t* p = find_process(pid);
	if (!p || !p->alive) { irq_restore(flag); return 0; }
	debug_log("process ");
	debug_log_decimal((uint32_t)pid);
	debug_log(" (");
	debug_log(p->name);
	debug_log(") ended by the system\n");
	end_process(p);
	irq_restore(flag);
	return 1;
}

int process_info_list(ritos_process_info_k* out, int max) {
	int n = 0;
	int flag = irq_save();
	for (process_t* p = g_processes; p && n < max; p = p->next) {
		if (!p->alive) continue;
		out[n].pid = p->pid;
		copy_name(out[n].name, p->name);
		out[n].memory_kb = (p->heap_end - USER_HEAP_BASE) / 1024 + USER_STACK_INITIAL / 1024;
		n++;
	}
	irq_restore(flag);
	return n;
}

/* The argument a program was started with (a file to open) */
int process_get_argument(char* out, int max) {
	process_t* p = g_current ? g_current->process : 0;
	if (!p || max <= 0) return 0;
	int n = 0;
	while (p->argument[n] && n < max - 1) { out[n] = p->argument[n]; n++; }
	out[n] = '\0';
	return n;
}
