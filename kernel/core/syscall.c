#include <kernel/syscall.h>
#include <kernel/scheduler.h>
#include <kernel/virtual_memory.h>
#include <kernel/user_layout.h>
#include <kernel/string.h>
#include <kernel/framebuffer.h>
#include <kernel/window_server.h>
#include <rit/ritos_api.h>

/*
 * Kernel half of the system gate (see syscall.h) plus the small runtime
 * that serves memory allocation and app launching inside each process.
 */

#define API_SLOT(field) (offsetof(struct RitOS_API, field) / sizeof(void*))

typedef uint32_t (*syscall_function_t)(uint32_t, uint32_t, uint32_t, uint32_t,
                                       uint32_t, uint32_t, uint32_t, uint32_t);

static const struct RitOS_API* g_kernel_api = 0;
static void*                   g_dispatch[SYSCALL_API_SLOTS];
static struct RitOS_API        g_gate_table;

extern char system_gate_stubs[];
extern char system_gate_exit[];

/* ── Pointer checks for calls that write into program memory ──────────── */

static int writable(uint32_t address, uint32_t size) {
	return vm_is_user_range(address, size) && vm_user_accessible(address, size, 1);
}
#define NEED_WRITABLE(p, size) do { if (!writable((uint32_t)(p), (size))) return 0; } while (0)

static uint32_t checked_poll_mouse(uint32_t x, uint32_t y, uint32_t b) {
	NEED_WRITABLE(x, 4); NEED_WRITABLE(y, 4); NEED_WRITABLE(b, 1);
	return (uint32_t)g_kernel_api->poll_mouse((int*)x, (int*)y, (uint8_t*)b);
}

static uint32_t checked_poll_mouse_px(uint32_t x, uint32_t y, uint32_t b) {
	NEED_WRITABLE(x, 4); NEED_WRITABLE(y, 4); NEED_WRITABLE(b, 1);
	return (uint32_t)g_kernel_api->poll_mouse_px((int*)x, (int*)y, (uint8_t*)b);
}

static uint32_t checked_poll_keyboard(uint32_t c) {
	NEED_WRITABLE(c, 1);
	return (uint32_t)g_kernel_api->poll_keyboard((char*)c);
}

static uint32_t checked_get_time(uint32_t h, uint32_t m, uint32_t s) {
	NEED_WRITABLE(h, 4); NEED_WRITABLE(m, 4); NEED_WRITABLE(s, 4);
	g_kernel_api->get_time((int*)h, (int*)m, (int*)s);
	return 0;
}

static uint32_t checked_get_date(uint32_t y, uint32_t m, uint32_t d) {
	NEED_WRITABLE(y, 4); NEED_WRITABLE(m, 4); NEED_WRITABLE(d, 4);
	g_kernel_api->get_date((int*)y, (int*)m, (int*)d);
	return 0;
}

static uint32_t checked_vfs_read_file(uint32_t name, uint32_t length) {
	if (length) NEED_WRITABLE(length, 4);
	return (uint32_t)g_kernel_api->vfs_read_file((const char*)name, (int*)length);
}

static uint32_t checked_vfs_get_file_list(uint32_t names, uint32_t max) {
	if ((int)max <= 0) return 0;
	if (max > 4096) max = 4096;
	NEED_WRITABLE(names, max * sizeof(char*));
	return (uint32_t)g_kernel_api->vfs_get_file_list((const char**)names, (int)max);
}

static uint32_t checked_storage_describe(uint32_t out, uint32_t max) {
	if ((int)max <= 0) return 0;
	NEED_WRITABLE(out, max);
	return (uint32_t)g_kernel_api->storage_describe((char*)out, (int)max);
}

static uint32_t checked_window_info(uint32_t id, uint32_t out) {
	NEED_WRITABLE(out, sizeof(ritos_window_info));
	return (uint32_t)window_info((int)id, (ritos_window_info*)out);
}

static uint32_t checked_window_list(uint32_t out, uint32_t max) {
	if ((int)max <= 0) return 0;
	if (max > 64) max = 64;
	NEED_WRITABLE(out, max * sizeof(ritos_window_entry));
	return (uint32_t)window_list((ritos_window_entry*)out, (int)max);
}

static uint32_t checked_wait_event(uint32_t out, uint32_t timeout) {
	NEED_WRITABLE(out, sizeof(ritos_event));
	return (uint32_t)window_wait_event((ritos_event*)out, timeout);
}

/* ── Drawing goes into the program's own window ──────────────────────────
 * For every drawing call the kernel switches the framebuffer target to the
 * surface the program chose with window_begin_paint, and moves the
 * coordinates by the paint origin. Programs never draw on the screen
 * itself; the compositor does. */

static uint8_t g_draw_call[SYSCALL_API_SLOTS];
static int8_t  g_draw_x[SYSCALL_API_SLOTS], g_draw_y[SYSCALL_API_SLOTS];
static uint8_t g_present_call[SYSCALL_API_SLOTS];

static void draw_call(uint32_t slot, int x_argument, int y_argument) {
	g_draw_call[slot] = 1;
	g_draw_x[slot] = (int8_t)x_argument;
	g_draw_y[slot] = (int8_t)y_argument;
}

static void setup_draw_calls(void) {
	memset(g_draw_call, 0, sizeof(g_draw_call));
	memset(g_present_call, 0, sizeof(g_present_call));
	draw_call(API_SLOT(draw_char), -1, -1);
	draw_call(API_SLOT(clear_screen), -1, -1);
	draw_call(API_SLOT(fb_fill_rect), 0, 1);
	draw_call(API_SLOT(fb_fill_rect_blend), 0, 1);
	draw_call(API_SLOT(fb_blit_argb), 1, 2);
	draw_call(API_SLOT(fb_draw_string_px), 3, 4);
	draw_call(API_SLOT(fb_fill_grad_v), 0, 1);
	draw_call(API_SLOT(fb_fill_grad_h), 0, 1);
	draw_call(API_SLOT(fb_fill_rounded_rect), 0, 1);
	draw_call(API_SLOT(fb_fill_circle), 0, 1);
	draw_call(API_SLOT(fb_draw_hline_px), 0, 1);
	draw_call(API_SLOT(fb_blit_argb_scaled), 3, 4);
	draw_call(API_SLOT(fb_draw_string_scaled), 2, 3);
	draw_call(API_SLOT(fb_draw_wallpaper), -1, -1);
	draw_call(API_SLOT(fb_draw_text), 1, 2);
	draw_call(API_SLOT(fb_stroke_rounded_rect), 0, 1);
	draw_call(API_SLOT(fb_shadow_rounded_rect), 0, 1);
	g_present_call[API_SLOT(flush)] = 1;
	g_present_call[API_SLOT(fb_flush_px)] = 1;
}

static uint32_t run_draw_call(syscall_function_t f, uint32_t number, uint32_t* a) {
	uint32_t* pixels;
	int width, height, ox, oy;
	if (!window_paint_target(&pixels, &width, &height, &ox, &oy)) return 0;
	if (g_draw_x[number] >= 0) a[(int)g_draw_x[number]] -= (uint32_t)ox;
	if (g_draw_y[number] >= 0) a[(int)g_draw_y[number]] -= (uint32_t)oy;
	fb_target_set(pixels, width, height, ox, oy);
	uint32_t r = f(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
	fb_target_reset();
	return r;
}

/* ── Setup ────────────────────────────────────────────────────────────── */

/* Runs in user mode, inside each program: see the bottom of this file */
static void* gate_allocate(size_t size);
static void  gate_free(void* pointer);
static void  gate_launch_app(const char* title);
static void  gate_register_launch_handler(void (*handler)(const char* title));

void syscall_init(const void* kernel_api) {
	g_kernel_api = (const struct RitOS_API*)kernel_api;
	const uint32_t slots = sizeof(struct RitOS_API) / sizeof(void*);

	/* Kernel side: every API function is callable as is ... */
	memset(g_dispatch, 0, sizeof(g_dispatch));
	memcpy(g_dispatch, kernel_api, slots * sizeof(void*));
	g_dispatch[0] = 0;                              /* version is data */

	/* ... except the ones that write through program pointers ... */
	g_dispatch[API_SLOT(poll_mouse)]        = (void*)checked_poll_mouse;
	g_dispatch[API_SLOT(poll_mouse_px)]     = (void*)checked_poll_mouse_px;
	g_dispatch[API_SLOT(poll_keyboard)]     = (void*)checked_poll_keyboard;
	g_dispatch[API_SLOT(get_time)]          = (void*)checked_get_time;
	g_dispatch[API_SLOT(get_date)]          = (void*)checked_get_date;
	g_dispatch[API_SLOT(vfs_read_file)]     = (void*)checked_vfs_read_file;
	g_dispatch[API_SLOT(vfs_get_file_list)] = (void*)checked_vfs_get_file_list;
	g_dispatch[API_SLOT(storage_describe)]  = (void*)checked_storage_describe;

	g_dispatch[API_SLOT(window_info)]       = (void*)checked_window_info;
	g_dispatch[API_SLOT(window_list)]       = (void*)checked_window_list;
	g_dispatch[API_SLOT(wait_event)]        = (void*)checked_wait_event;
	setup_draw_calls();

	/* ... and the ones a program never gets from the kernel */
	g_dispatch[API_SLOT(kmalloc)]                 = 0;
	g_dispatch[API_SLOT(kfree)]                   = 0;
	g_dispatch[API_SLOT(launch_app)]              = 0;
	g_dispatch[API_SLOT(register_launch_handler)] = 0;

	/* Program side: stubs for everything, local runtime for the rest */
	uint32_t* gate = (uint32_t*)&g_gate_table;
	for (uint32_t i = 0; i < slots; i++)
		gate[i] = (uint32_t)system_gate_stubs + i * 16;
	g_gate_table.version                 = g_kernel_api->version;
	g_gate_table.kmalloc                 = gate_allocate;
	g_gate_table.kfree                   = gate_free;
	g_gate_table.launch_app              = gate_launch_app;
	g_gate_table.register_launch_handler = gate_register_launch_handler;
}

const void* syscall_gate_table(void) {
	return &g_gate_table;
}

uint32_t syscall_exit_trampoline(void) {
	return (uint32_t)system_gate_exit;
}

uint32_t syscall_dispatch(uint32_t number, uint32_t argument_pointer) {
	uint32_t a[SYSCALL_MAX_ARGUMENTS];
	if (!vm_is_user_range(argument_pointer, sizeof(a)) ||
	    !vm_user_accessible(argument_pointer, sizeof(a), 0)) {
		process_fault_current("Bad system call arguments", 0, argument_pointer);
	}
	memcpy(a, (const void*)argument_pointer, sizeof(a));

	if (number < SYSCALL_API_SLOTS) {
		syscall_function_t f = (syscall_function_t)g_dispatch[number];
		if (!f) return 0;
		if (window_server_running()) {
			/* The screen belongs to the compositor */
			if (g_draw_call[number]) return run_draw_call(f, number, a);
			if (g_present_call[number]) {
				int id = process_get_paint_target(0, 0);
				if (id) window_present(id, 0, 0, 0, 0);
				return 0;
			}
			if (number == API_SLOT(poll_keyboard) || number == API_SLOT(poll_mouse) ||
			    number == API_SLOT(poll_mouse_px) || number == API_SLOT(fb_set_cursor_image) ||
			    number == API_SLOT(fb_set_cursor_pos))
				return 0;
			/* Input belongs to windows now: waiting for it is a nap */
			if (number == API_SLOT(wait_for_input)) {
				scheduler_sleep_ms(a[0] ? a[0] : 50);
				return 0;
			}
		}
		return f(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
	}

	switch (number) {
	case SYSCALL_EXIT:     process_exit_current((int)a[0]);
	case SYSCALL_HEAP_END: return process_set_heap_end(a[0]);
	case SYSCALL_YIELD:    scheduler_yield(); return 0;
	default:               return 0;
	}
}

/* ══ Per-process runtime (user mode) ══════════════════════════════════════
 *
 * Everything below runs in ring 3 inside the calling program. Its state
 * lives in the process's own runtime page, so processes never share it.
 * Only raw gate traps are used to reach the kernel.
 */

#define GATE_MAGIC_USED 0xA110C8EDu
#define GATE_MAGIC_FREE 0xF7EEB10Cu
#define GATE_MIN_SPLIT  32u
#define GATE_GROW_STEP  0x10000u

typedef struct gate_block {
	uint32_t magic;
	uint32_t size;
	struct gate_block* prev;
	struct gate_block* next;
} gate_block_t;

typedef struct {
	void (*launch_handler)(const char* title);
	uint32_t      heap_break;    /* end of the area handed out so far */
	uint32_t      heap_mapped;   /* end of what the kernel has mapped  */
	gate_block_t* head;
	gate_block_t* tail;
} gate_runtime_t;

#define RUNTIME ((gate_runtime_t*)USER_RUNTIME_PAGE)

static inline uint32_t gate_trap(uint32_t number, uint32_t* arguments) {
	uint32_t result;
	__asm__ volatile("int $0x80" : "=a"(result)
	                 : "a"(number), "b"(arguments) : "memory");
	return result;
}

void syscall_prepare_process_runtime(void) {
	gate_runtime_t* r = RUNTIME;
	memset(r, 0, sizeof(*r));
	r->heap_break  = USER_HEAP_BASE;
	r->heap_mapped = USER_HEAP_BASE;
}

static int gate_grow(uint32_t needed_end) {
	gate_runtime_t* r = RUNTIME;
	if (needed_end <= r->heap_mapped) return 1;
	uint32_t want = (needed_end + GATE_GROW_STEP - 1) & ~(GATE_GROW_STEP - 1);
	uint32_t args[SYSCALL_MAX_ARGUMENTS] = { want };
	r->heap_mapped = gate_trap(SYSCALL_HEAP_END, args);
	return r->heap_mapped >= needed_end;
}

static void* gate_allocate(size_t size) {
	gate_runtime_t* r = RUNTIME;
	if (size == 0) size = 1;
	if (size > USER_HEAP_END - USER_HEAP_BASE) return 0;
	size = (size + 15) & ~15u;

	for (gate_block_t* b = r->head; b; b = b->next) {
		if (b->magic != GATE_MAGIC_FREE || b->size < size) continue;
		if (b->size >= size + sizeof(gate_block_t) + GATE_MIN_SPLIT) {
			gate_block_t* n = (gate_block_t*)((uint8_t*)(b + 1) + size);
			n->magic = GATE_MAGIC_FREE;
			n->size  = b->size - size - sizeof(gate_block_t);
			n->prev  = b;
			n->next  = b->next;
			if (b->next) b->next->prev = n; else r->tail = n;
			b->next = n;
			b->size = size;
		}
		b->magic = GATE_MAGIC_USED;
		uint8_t* p = (uint8_t*)(b + 1);
		for (uint32_t i = 0; i < b->size; i++) p[i] = 0;
		return p;
	}

	uint32_t start = r->heap_break;
	uint32_t end   = start + sizeof(gate_block_t) + size;
	if (end > USER_HEAP_END || end < start || !gate_grow(end)) return 0;
	gate_block_t* b = (gate_block_t*)start;
	b->magic = GATE_MAGIC_USED;
	b->size  = size;
	b->prev  = r->tail;
	b->next  = 0;
	if (r->tail) r->tail->next = b; else r->head = b;
	r->tail = b;
	r->heap_break = end;
	return b + 1;        /* fresh pages are already zero */
}

static void gate_free(void* pointer) {
	if (!pointer) return;
	gate_block_t* b = ((gate_block_t*)pointer) - 1;
	if ((uint32_t)b < USER_HEAP_BASE || (uint32_t)b >= RUNTIME->heap_break) return;
	if (b->magic != GATE_MAGIC_USED) return;
	b->magic = GATE_MAGIC_FREE;
	gate_runtime_t* r = RUNTIME;
	if (b->next && b->next->magic == GATE_MAGIC_FREE) {
		gate_block_t* n = b->next;
		b->size += sizeof(gate_block_t) + n->size;
		b->next  = n->next;
		if (n->next) n->next->prev = b; else r->tail = b;
	}
	if (b->prev && b->prev->magic == GATE_MAGIC_FREE) {
		gate_block_t* p = b->prev;
		p->size += sizeof(gate_block_t) + b->size;
		p->next  = b->next;
		if (b->next) b->next->prev = p; else r->tail = p;
	}
}

static void gate_launch_app(const char* title) {
	if (RUNTIME->launch_handler) RUNTIME->launch_handler(title);
	else g_gate_table.spawn(title);      /* every app is its own program */
}

static void gate_register_launch_handler(void (*handler)(const char* title)) {
	RUNTIME->launch_handler = handler;
}
