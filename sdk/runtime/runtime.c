// SPDX-License-Identifier: GPL-2.0-only
/*
 * RitOS SDK runtime: the small piece of system code that is linked into
 * every program.
 *
 *  - builds the program's RitOS_API table (one system call stub per slot)
 *  - gives the program its own heap (malloc/free) on pages the kernel maps
 *    on request
 *  - keeps a few compatibility services for older programs: file contents
 *    and listings as pointers (copied into the program's heap)
 *  - calls the program (main, or the older _start(api) entry) and ends it
 *
 * Nothing here touches kernel memory or hardware: the only way out of the
 * program is the system call instruction.
 */
#include <ritos.h>

#define SYSCALL_EXIT      0x100
#define SYSCALL_HEAP_END  0x101
#define SYSCALL_YIELD     0x102

#define HEAP_BASE   0x80000000u      /* see the kernel's user_layout.h */
#define HEAP_LIMIT  0xB0000000u

extern char ritos_syscall_stubs[];
extern uint32_t ritos_syscall(uint32_t number, const uint32_t* arguments);

static struct RitOS_API g_table;
const struct RitOS_API* ritos = 0;

/* ── Heap ─────────────────────────────────────────────────────────────── */

#define MAGIC_USED 0xA110C8EDu
#define MAGIC_FREE 0xF7EEB10Cu
#define MIN_SPLIT  32u
#define GROW_STEP  0x10000u

typedef struct block {
	uint32_t magic;
	uint32_t size;
	struct block* prev;
	struct block* next;
} block_t;

static uint32_t g_break  = HEAP_BASE;   /* end of what was handed out */
static uint32_t g_mapped = HEAP_BASE;   /* end of what the kernel mapped */
static block_t* g_head = 0;
static block_t* g_tail = 0;
static uint32_t g_in_use = 0;

static int grow(uint32_t needed_end) {
	if (needed_end <= g_mapped) return 1;
	uint32_t args[8] = { (needed_end + GROW_STEP - 1) & ~(GROW_STEP - 1) };
	g_mapped = ritos_syscall(SYSCALL_HEAP_END, args);
	return g_mapped >= needed_end;
}

void* malloc(size_t size) {
	if (size == 0) size = 1;
	if (size > HEAP_LIMIT - HEAP_BASE) return 0;
	size = (size + 15) & ~(size_t)15;

	for (block_t* b = g_head; b; b = b->next) {
		if (b->magic != MAGIC_FREE || b->size < size) continue;
		if (b->size >= size + sizeof(block_t) + MIN_SPLIT) {
			block_t* n = (block_t*)((uint8_t*)(b + 1) + size);
			n->magic = MAGIC_FREE;
			n->size  = b->size - size - sizeof(block_t);
			n->prev  = b;
			n->next  = b->next;
			if (b->next) b->next->prev = n; else g_tail = n;
			b->next = n;
			b->size = size;
		}
		b->magic = MAGIC_USED;
		g_in_use += b->size;
		memset(b + 1, 0, b->size);
		return b + 1;
	}

	uint32_t start = g_break;
	uint32_t end = start + sizeof(block_t) + size;
	if (end > HEAP_LIMIT || end < start || !grow(end)) return 0;
	block_t* b = (block_t*)start;
	b->magic = MAGIC_USED;
	b->size  = size;
	b->prev  = g_tail;
	b->next  = 0;
	if (g_tail) g_tail->next = b; else g_head = b;
	g_tail = b;
	g_break = end;
	g_in_use += size;
	return b + 1;                     /* fresh pages are already zero */
}

void free(void* pointer) {
	if (!pointer) return;
	block_t* b = ((block_t*)pointer) - 1;
	if ((uint32_t)b < HEAP_BASE || (uint32_t)b >= g_break || b->magic != MAGIC_USED) return;
	b->magic = MAGIC_FREE;
	g_in_use -= b->size;
	if (b->next && b->next->magic == MAGIC_FREE) {
		block_t* n = b->next;
		b->size += sizeof(block_t) + n->size;
		b->next  = n->next;
		if (n->next) n->next->prev = b; else g_tail = b;
	}
	if (b->prev && b->prev->magic == MAGIC_FREE) {
		block_t* p = b->prev;
		p->size += sizeof(block_t) + b->size;
		p->next  = b->next;
		if (b->next) b->next->prev = p; else g_tail = p;
	}
}

void* calloc(size_t count, size_t size) {
	if (size && count > 0xFFFFFFFFu / size) return 0;
	return malloc(count * size);          /* malloc already zeroes */
}

void* realloc(void* pointer, size_t size) {
	if (!pointer) return malloc(size);
	if (size == 0) { free(pointer); return 0; }
	block_t* b = ((block_t*)pointer) - 1;
	if (b->magic != MAGIC_USED) return 0;
	if (b->size >= size) return pointer;
	void* n = malloc(size);
	if (!n) return 0;
	memcpy(n, pointer, b->size);
	free(pointer);
	return n;
}

size_t rt_heap_in_use(void) { return g_in_use; }

char* strdup(const char* s) {
	size_t n = strlen(s);
	char* d = (char*)malloc(n + 1);
	if (d) memcpy(d, s, n + 1);
	return d;
}

char* rt_file_load(const char* path, int* length) {
	if (length) *length = 0;
	int size = ritos->vfs_size(path);
	if (size < 0) return 0;
	char* buffer = (char*)malloc((size_t)size + 1);
	if (!buffer) return 0;
	int got = ritos->vfs_read(path, buffer, size + 1);
	if (got < 0) { free(buffer); return 0; }
	if (got > size) got = size;
	buffer[got] = '\0';
	if (length) *length = got;
	return buffer;
}


/* ── Compatibility services for programs written before version 4 ───────
 * File contents and listings used to be pointers straight into kernel
 * memory. Now the runtime copies them into the program's own heap. */

#define CACHE_FILES 128

typedef struct {
	char  path[128];
	char* data;
	int   length;
} cached_file_t;

static cached_file_t g_files[CACHE_FILES];
static int g_next_file = 0;

/* Older programs keep the returned pointer for as long as they like, so a
 * file's buffer is only replaced when its contents changed, and a slot is
 * only reused after every other one has been taken. */
static const char* compat_read_file(const char* path, int* out_length) {
	if (out_length) *out_length = 0;
	if (!path) return 0;
	int size = ritos->vfs_size(path);
	if (size < 0) return 0;
	char* buffer = (char*)malloc((size_t)size + 1);
	if (!buffer) return 0;
	int got = ritos->vfs_read(path, buffer, size + 1);
	if (got < 0) { free(buffer); return 0; }
	if (got > size) got = size;
	buffer[got] = '\0';

	cached_file_t* slot = 0;
	for (int i = 0; i < CACHE_FILES; i++)
		if (g_files[i].data && strcmp(g_files[i].path, path) == 0) { slot = &g_files[i]; break; }
	if (slot && slot->length == got && memcmp(slot->data, buffer, (size_t)got) == 0) {
		free(buffer);                          /* unchanged: same pointer */
	} else {
		if (!slot) {
			slot = &g_files[g_next_file];
			g_next_file = (g_next_file + 1) % CACHE_FILES;
			strncpy(slot->path, path, sizeof(slot->path) - 1);
			slot->path[sizeof(slot->path) - 1] = '\0';
		}
		if (slot->data) free(slot->data);
		slot->data = buffer;
		slot->length = got;
	}
	if (out_length) *out_length = slot->length;
	return slot->data;
}

#define LIST_NAME 128
static char* g_list = 0;

static int compat_file_list(const char* names[], int max) {
	if (max <= 0) return 0;
	if (max > 512) max = 512;
	if (g_list) free(g_list);
	g_list = (char*)malloc((size_t)LIST_NAME * (size_t)max);
	if (!g_list) return 0;
	int n = ritos->vfs_list("", g_list, LIST_NAME, max);
	for (int i = 0; i < n; i++) names[i] = g_list + i * LIST_NAME;
	return n;
}

static void (*g_launch_handler)(const char* title) = 0;

static void compat_launch(const char* title) {
	if (g_launch_handler) g_launch_handler(title);
	else ritos->spawn(title);
}

static void compat_register_launch(void (*handler)(const char* title)) {
	g_launch_handler = handler;
}

static void* compat_kmalloc(size_t size) { return malloc(size); }
static void  compat_kfree(void* p) { free(p); }
static size_t compat_heap_usage(void) { return g_in_use; }

/* ── Program lifetime ─────────────────────────────────────────────────── */

void rt_exit(int code) {
	uint32_t args[8] = { (uint32_t)code };
	ritos_syscall(SYSCALL_EXIT, args);
	for (;;) {}
}

void rt_yield(void) {
	uint32_t args[8] = { 0 };
	ritos_syscall(SYSCALL_YIELD, args);
}

/* Programs provide main(); older ones an _start(api) entry instead */
extern int main(void) __attribute__((weak));
extern void _start(const struct RitOS_API* api) __attribute__((weak));

void ritos_runtime_start(void) {
	uint32_t* slots = (uint32_t*)&g_table;
	const uint32_t count = sizeof(g_table) / sizeof(void*);
	for (uint32_t i = 0; i < count; i++)
		slots[i] = (uint32_t)ritos_syscall_stubs + i * 16;
	g_table.version                 = RITOS_API_VERSION;
	g_table.kmalloc                 = compat_kmalloc;
	g_table.kfree                   = compat_kfree;
	g_table.get_heap_usage          = compat_heap_usage;
	g_table.vfs_read_file           = compat_read_file;
	g_table.vfs_get_file_list       = compat_file_list;
	g_table.launch_app              = compat_launch;
	g_table.register_launch_handler = compat_register_launch;
	ritos = &g_table;

	int code = 0;
	if (main) code = main();
	else if (_start) _start(&g_table);
	rt_exit(code);
}
