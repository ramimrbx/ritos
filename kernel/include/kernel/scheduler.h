/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef KERNEL_SCHEDULER_H
#define KERNEL_SCHEDULER_H

/*
 * Threads and processes.
 *
 * A process is an address space plus the threads running in it. Kernel
 * threads live in the kernel space and never leave ring 0. User processes
 * run their program in ring 3 and reach the kernel only through the system
 * gate (syscall.h), so a crash inside a program ends that process alone.
 *
 * Scheduling is preemptive round robin: the timer interrupt ends a thread's
 * time slice whenever it was interrupted in user mode or while idle.
 * Kernel code itself is never preempted, which keeps every driver free of
 * locking as long as it only runs on behalf of system calls and its own
 * interrupt handler.
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define THREAD_NAME_MAX 24
#define TIME_SLICE_MS   10

typedef enum {
	THREAD_READY,
	THREAD_RUNNING,
	THREAD_SLEEPING,        /* until wake_tick */
	THREAD_WAITING_INPUT,   /* until input arrives or wake_tick */
	THREAD_WAITING_EVENT,   /* until its process is signalled or wake_tick */
	THREAD_DEAD
} thread_state_t;

/* Make the code that is running now the first kernel thread ("kernel"),
 * and start the idle thread. */
void scheduler_init(void);

/* Start a kernel thread. Returns its id or -1. */
int  thread_create_kernel(const char* name, void (*entry)(void*), void* argument);

/* Load a program (.rbx of type program) into a new process and start it.
 * argument (kernel memory, may be null) is what the program can read with
 * program_argument. Returns the pid or -1. */
int  process_spawn(const char* path, const char* argument);

int  process_is_alive(int pid);
int  process_count(void);

/* Called by the timer interrupt every tick. preemptible: the interrupted
 * code was user mode or the idle loop. */
void scheduler_tick(int preemptible);

void scheduler_yield(void);
void scheduler_sleep_ms(uint32_t milliseconds);

/* Block until keyboard/mouse input arrives or the timeout passes (0 = no
 * timeout). Returns 1 if woken by input. */
int  scheduler_wait_input(uint32_t timeout_ms);
void scheduler_notify_input(void);      /* from input interrupt handlers */

void thread_exit(void) __attribute__((noreturn));
void process_exit_current(int code) __attribute__((noreturn));

/* The running user process did something fatal (bad memory access, illegal
 * instruction, ...). It is ended; the rest of the system carries on. */
void process_fault_current(const char* reason, uint32_t instruction,
                           uint32_t address) __attribute__((noreturn));

int  scheduler_current_is_user(void);
int  scheduler_current_pid(void);
const char* scheduler_current_name(void);

/* Program heap end for the current process (brk). Returns the new end, or
 * the unchanged end when the request cannot be met. */
uint32_t process_set_heap_end(uint32_t new_end);

/* Events for programs: a process sleeps in scheduler_wait_event until
 * scheduler_signal_process wakes it (or the timeout passes). Returns 1 when
 * signalled. */
int  scheduler_wait_event(uint32_t timeout_ms);
void scheduler_signal_process(int pid);

/* Which window the current process draws into (window server), and the
 * canvas control inside it (UI toolkit) */
void process_set_paint_target(int window, int origin_x, int origin_y);
int  process_get_paint_target(int* origin_x, int* origin_y);
void process_set_paint_control(int control);
int  process_get_paint_control(void);

/* Argument a program was started with */
int  process_get_argument(char* out, int max);

/* End a program; 1 if it was running */
int  process_terminate(int pid);

typedef struct {
	int      pid;
	char     name[THREAD_NAME_MAX];
	uint32_t memory_kb;
} ritos_process_info_k;
int  process_info_list(ritos_process_info_k* out, int max);

int  process_program_path(int pid, char* out, int max);
int  process_find_by_program(const char* path);   /* pid or -1 */

/* A page fault inside the stack area: map the page. 1 if it did. */
int  process_grow_stack(uint32_t address);

struct address_space;
struct address_space* process_address_space(int pid);  /* null if gone */

/* Statistics for the system monitor */
uint32_t scheduler_idle_permille(void);   /* idle share of the last second */

#ifdef __cplusplus
}
#endif

#endif
