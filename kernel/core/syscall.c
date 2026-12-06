// SPDX-License-Identifier: GPL-2.0-only
#include <kernel/syscall.h>
#include <kernel/scheduler.h>
#include <kernel/virtual_memory.h>
#include <kernel/user_layout.h>
#include <kernel/string.h>
#include <kernel/framebuffer.h>
#include <kernel/window_server.h>
#include <rit/ritos_api.h>

/*
 * Kernel side of the system gate (see syscall.h).
 *
 * Programs reach the kernel only through `int 0x80` with a call number
 * (the RitOS_API slot) and a pointer to their stack arguments. Before a
 * call runs, every pointer it receives is checked: memory the kernel will
 * write into must be writable program memory, and memory it reads from
 * must belong to the program, so no call can be used to read or change
 * kernel memory or another program.
 */

#define API_SLOT(field) (offsetof(struct RitOS_API, field) / sizeof(void*))

typedef uint32_t (*syscall_function_t)(uint32_t, uint32_t, uint32_t, uint32_t,
                                       uint32_t, uint32_t, uint32_t, uint32_t);

static const struct RitOS_API* g_kernel_api = 0;
static void*   g_dispatch[SYSCALL_API_SLOTS];
/* Arguments that are pointers the kernel reads (bit n = argument n);
 * each must be null or inside the program's half of memory */
static uint8_t g_pointer_args[SYSCALL_API_SLOTS];

/* ── Pointer checks ───────────────────────────────────────────────────── */

static int writable(uint32_t address, uint32_t size) {
	return vm_is_user_range(address, size) && vm_user_accessible(address, size, 1);
}

static int readable(uint32_t address, uint32_t size) {
	return vm_is_user_range(address, size) && vm_user_accessible(address, size, 0);
}

#define NEED_WRITABLE(p, size) do { if (!writable((uint32_t)(p), (size))) return 0; } while (0)
#define NEED_READABLE(p, size) do { if (!readable((uint32_t)(p), (size))) return 0; } while (0)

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

static uint32_t checked_storage_describe(uint32_t out, uint32_t max) {
	if ((int)max <= 0) return 0;
	NEED_WRITABLE(out, max);
	return (uint32_t)g_kernel_api->storage_describe((char*)out, (int)max);
}

static uint32_t checked_window_info(uint32_t id, uint32_t out) {
	NEED_WRITABLE(out, sizeof(ritos_window_info));
	return (uint32_t)g_kernel_api->window_info((int)id, (ritos_window_info*)out);
}

static uint32_t checked_window_list(uint32_t out, uint32_t max) {
	if ((int)max <= 0) return 0;
	if (max > 64) max = 64;
	NEED_WRITABLE(out, max * sizeof(ritos_window_entry));
	return (uint32_t)g_kernel_api->window_list((ritos_window_entry*)out, (int)max);
}

static uint32_t checked_wait_event(uint32_t out, uint32_t timeout) {
	NEED_WRITABLE(out, sizeof(ritos_event));
	return (uint32_t)g_kernel_api->wait_event((ritos_event*)out, timeout);
}

static uint32_t checked_vfs_read(uint32_t path, uint32_t buffer, uint32_t max) {
	if ((int)max <= 0) return 0;
	NEED_WRITABLE(buffer, max);
	return (uint32_t)g_kernel_api->vfs_read((const char*)path, (char*)buffer, (int)max);
}

static uint32_t checked_vfs_list(uint32_t prefix, uint32_t names, uint32_t size, uint32_t max) {
	if ((int)max <= 0 || (int)size <= 0 || size > 1024 || max > 4096) return 0;
	NEED_WRITABLE(names, size * max);
	return (uint32_t)g_kernel_api->vfs_list((const char*)prefix, (char*)names, (int)size, (int)max);
}

static uint32_t checked_process_list(uint32_t out, uint32_t max) {
	if ((int)max <= 0) return 0;
	if (max > 64) max = 64;
	NEED_WRITABLE(out, max * sizeof(ritos_process_info));
	return (uint32_t)g_kernel_api->process_list((ritos_process_info*)out, (int)max);
}

static uint32_t checked_wallpaper_thumbnail(uint32_t index, uint32_t out, uint32_t w, uint32_t h) {
	if ((int)w <= 0 || (int)h <= 0 || w > 1024 || h > 1024) return 0;
	NEED_WRITABLE(out, w * h * 4);
	return (uint32_t)g_kernel_api->wallpaper_thumbnail((int)index, (uint32_t*)out, (int)w, (int)h);
}

static uint32_t checked_sysinfo(uint32_t out) {
	NEED_WRITABLE(out, sizeof(ritos_sysinfo));
	return (uint32_t)g_kernel_api->sysinfo((ritos_sysinfo*)out);
}

static uint32_t checked_ui_get_text(uint32_t window, uint32_t control, uint32_t out, uint32_t max) {
	if ((int)max <= 0) return 0;
	if (max > 1024 * 1024) max = 1024 * 1024;
	NEED_WRITABLE(out, max);
	return (uint32_t)g_kernel_api->ui_get_text((int)window, (int)control, (char*)out, (int)max);
}

static uint32_t checked_program_argument(uint32_t out, uint32_t max) {
	if ((int)max <= 0) return 0;
	NEED_WRITABLE(out, max);
	return (uint32_t)g_kernel_api->program_argument((char*)out, (int)max);
}

static uint32_t checked_clipboard_set(uint32_t text, uint32_t length) {
	if ((int)length < 0 || length > 1024 * 1024) return 0;
	if (length) NEED_READABLE(text, length);
	return (uint32_t)g_kernel_api->clipboard_set((const char*)text, (int)length);
}

static uint32_t checked_clipboard_get(uint32_t out, uint32_t max) {
	if ((int)max <= 0) return (uint32_t)g_kernel_api->clipboard_get(0, 0);
	if (max > 1024 * 1024) max = 1024 * 1024;
	NEED_WRITABLE(out, max);
	return (uint32_t)g_kernel_api->clipboard_get((char*)out, (int)max);
}

static uint32_t checked_display_modes(uint32_t out, uint32_t max) {
	if ((int)max <= 0) return 0;
	if (max > 16) max = 16;
	NEED_WRITABLE(out, max * sizeof(ritos_display_mode));
	return (uint32_t)g_kernel_api->display_modes((ritos_display_mode*)out, (int)max);
}

static uint32_t checked_display_get(uint32_t out) {
	NEED_WRITABLE(out, sizeof(ritos_display_mode));
	return (uint32_t)g_kernel_api->display_get((ritos_display_mode*)out);
}

static uint32_t checked_net_info(uint32_t out) {
	NEED_WRITABLE(out, sizeof(ritos_net_info));
	return (uint32_t)g_kernel_api->net_info((ritos_net_info*)out);
}

static uint32_t checked_net_resolve(uint32_t host, uint32_t address) {
	NEED_WRITABLE(address, 4);
	return (uint32_t)g_kernel_api->net_resolve((const char*)host, (uint32_t*)address);
}

static uint32_t checked_net_send(uint32_t handle, uint32_t data, uint32_t length) {
	if ((int)length <= 0) return 0;
	NEED_READABLE(data, length);
	return (uint32_t)g_kernel_api->net_send((int)handle, (const void*)data, (int)length);
}

static uint32_t checked_net_receive(uint32_t handle, uint32_t out, uint32_t max, uint32_t timeout) {
	if ((int)max <= 0) return (uint32_t)-1;
	NEED_WRITABLE(out, max);
	return (uint32_t)g_kernel_api->net_receive((int)handle, (void*)out, (int)max, (int)timeout);
}

static uint32_t checked_device_list(uint32_t out, uint32_t max) {
	if ((int)max <= 0 || max > 65536) return 0;
	NEED_WRITABLE(out, max);
	return (uint32_t)g_kernel_api->device_list((char*)out, (int)max);
}

static uint32_t checked_file_dialog_result(uint32_t id, uint32_t out, uint32_t max) {
	if ((int)max <= 0) return 0;
	if (max > 4096) max = 4096;
	NEED_WRITABLE(out, max);
	return (uint32_t)g_kernel_api->file_dialog_result((int)id, (char*)out, (int)max);
}

static uint32_t checked_ui_set_image(uint32_t window, uint32_t control, uint32_t argb,
                                     uint32_t w, uint32_t h) {
	if (argb) {
		if ((int)w <= 0 || (int)h <= 0 || w > 4096 || h > 4096) return 0;
		NEED_READABLE(argb, w * h * 4);
	}
	return (uint32_t)g_kernel_api->ui_set_image((int)window, (int)control,
	                                            (const uint32_t*)argb, (int)w, (int)h);
}

static uint32_t checked_ui_menu(uint32_t window, uint32_t items, uint32_t count,
                                uint32_t x, uint32_t y) {
	if ((int)count <= 0 || count > 24) return (uint32_t)-1;
	if (!readable(items, count * sizeof(ritos_menu_item))) return (uint32_t)-1;
	const ritos_menu_item* m = (const ritos_menu_item*)items;
	for (uint32_t i = 0; i < count; i++)
		if (m[i].text && !vm_is_user_range((uint32_t)m[i].text, 1)) return (uint32_t)-1;
	return (uint32_t)g_kernel_api->ui_menu((int)window, m, (int)count, (int)x, (int)y);
}

static uint32_t checked_window_create(uint32_t spec) {
	if (!readable(spec, sizeof(ritos_window_spec))) return (uint32_t)-1;
	const ritos_window_spec* s = (const ritos_window_spec*)spec;
	if (s->title && !vm_is_user_range((uint32_t)s->title, 1)) return (uint32_t)-1;
	return (uint32_t)g_kernel_api->window_create(s);
}

static uint32_t checked_blit(uint32_t pixels, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
	if ((int)w <= 0 || (int)h <= 0 || w > 4096 || h > 4096) return 0;
	NEED_READABLE(pixels, w * h * 4);
	g_kernel_api->fb_blit_argb((const uint32_t*)pixels, (int)x, (int)y, (int)w, (int)h);
	return 0;
}

static uint32_t checked_blit_scaled(uint32_t src, uint32_t sw, uint32_t sh, uint32_t dx,
                                    uint32_t dy, uint32_t dw, uint32_t dh) {
	if ((int)sw <= 0 || (int)sh <= 0 || sw > 4096 || sh > 4096) return 0;
	NEED_READABLE(src, sw * sh * 4);
	g_kernel_api->fb_blit_argb_scaled((const uint32_t*)src, (int)sw, (int)sh,
	                                  (int)dx, (int)dy, (int)dw, (int)dh);
	return 0;
}

/* ── Drawing goes into the program's own window or canvas ────────────────
 * For every drawing call the kernel switches the framebuffer target to the
 * surface the program chose (window_begin_paint / ui_canvas_begin) and
 * moves the coordinates by the paint origin. Programs never draw on the
 * screen itself; the compositor does. */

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
	draw_call(API_SLOT(fb_fill_rect), 0, 1);
	draw_call(API_SLOT(fb_fill_rect_blend), 0, 1);
	draw_call(API_SLOT(fb_blit_argb), 1, 2);
	draw_call(API_SLOT(fb_fill_grad_v), 0, 1);
	draw_call(API_SLOT(fb_fill_grad_h), 0, 1);
	draw_call(API_SLOT(fb_fill_rounded_rect), 0, 1);
	draw_call(API_SLOT(fb_fill_circle), 0, 1);
	draw_call(API_SLOT(fb_draw_hline_px), 0, 1);
	draw_call(API_SLOT(fb_blit_argb_scaled), 3, 4);
	draw_call(API_SLOT(fb_draw_wallpaper), -1, -1);
	draw_call(API_SLOT(fb_draw_text), 1, 2);
	draw_call(API_SLOT(fb_stroke_rounded_rect), 0, 1);
	draw_call(API_SLOT(fb_shadow_rounded_rect), 0, 1);
	draw_call(API_SLOT(fb_draw_line), 0, 1);
	draw_call(API_SLOT(fb_clear), -1, -1);
	g_present_call[API_SLOT(flush)] = 1;
	g_present_call[API_SLOT(fb_flush_px)] = 1;
}

static uint32_t run_draw_call(syscall_function_t f, uint32_t number, uint32_t* a) {
	uint32_t* pixels;
	int width, height, ox, oy;
	if (!window_paint_target(&pixels, &width, &height, &ox, &oy)) return 0;
	/* fb_draw_line has a second point to move as well */
	if (number == API_SLOT(fb_draw_line)) { a[2] -= (uint32_t)ox; a[3] -= (uint32_t)oy; }
	if (g_draw_x[number] >= 0) a[(int)g_draw_x[number]] -= (uint32_t)ox;
	if (g_draw_y[number] >= 0) a[(int)g_draw_y[number]] -= (uint32_t)oy;
	fb_target_set(pixels, width, height, ox, oy);
	uint32_t r = f(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
	fb_target_reset();
	return r;
}

/* ── Setup ────────────────────────────────────────────────────────────── */

static void pointer_arg(uint32_t slot, int argument) {
	g_pointer_args[slot] |= (uint8_t)(1u << argument);
}

static void setup_pointer_args(void) {
	memset(g_pointer_args, 0, sizeof(g_pointer_args));
	pointer_arg(API_SLOT(print), 0);
	pointer_arg(API_SLOT(println), 0);
	pointer_arg(API_SLOT(vfs_exists), 0);
	pointer_arg(API_SLOT(vfs_create_file), 0); pointer_arg(API_SLOT(vfs_create_file), 1);
	pointer_arg(API_SLOT(vfs_write_file), 0);  pointer_arg(API_SLOT(vfs_write_file), 1);
	pointer_arg(API_SLOT(vfs_delete_file), 0);
	pointer_arg(API_SLOT(vfs_rename_file), 0); pointer_arg(API_SLOT(vfs_rename_file), 1);
	pointer_arg(API_SLOT(load_rbx), 0);
	pointer_arg(API_SLOT(storage_export), 0);
	pointer_arg(API_SLOT(storage_delete), 0);
	pointer_arg(API_SLOT(storage_rename), 0); pointer_arg(API_SLOT(storage_rename), 1);
	pointer_arg(API_SLOT(fb_draw_text), 0);
	pointer_arg(API_SLOT(fb_text_width), 0);
	pointer_arg(API_SLOT(window_set_title), 1);
	pointer_arg(API_SLOT(spawn), 0);
	pointer_arg(API_SLOT(vfs_read), 0);
	pointer_arg(API_SLOT(vfs_size), 0);
	pointer_arg(API_SLOT(vfs_list), 0);
	pointer_arg(API_SLOT(ui_window_create), 0);
	pointer_arg(API_SLOT(ui_create), 6);
	pointer_arg(API_SLOT(ui_set_text), 2);
	pointer_arg(API_SLOT(ui_append_text), 2);
	pointer_arg(API_SLOT(ui_list_add), 2); pointer_arg(API_SLOT(ui_list_add), 3);
	pointer_arg(API_SLOT(ui_dialog), 1); pointer_arg(API_SLOT(ui_dialog), 2);
	pointer_arg(API_SLOT(ui_dialog), 3);
	pointer_arg(API_SLOT(spawn_with), 0); pointer_arg(API_SLOT(spawn_with), 1);
	pointer_arg(API_SLOT(file_dialog), 2); pointer_arg(API_SLOT(file_dialog), 3);
	pointer_arg(API_SLOT(file_dialog), 4);
	pointer_arg(API_SLOT(file_dialog_reply), 1);
	pointer_arg(API_SLOT(net_resolve), 0);
}

_Static_assert(sizeof(struct RitOS_API) / sizeof(void*) <= SYSCALL_API_SLOTS,
               "the RitOS API has more functions than system call slots");

void syscall_init(const void* kernel_api) {
	g_kernel_api = (const struct RitOS_API*)kernel_api;
	const uint32_t slots = sizeof(struct RitOS_API) / sizeof(void*);

	/* Every API function is callable as is ... */
	memset(g_dispatch, 0, sizeof(g_dispatch));
	memcpy(g_dispatch, kernel_api, slots * sizeof(void*));
	g_dispatch[0] = 0;                              /* version is data */

	/* ... except the ones that write through program pointers ... */
	g_dispatch[API_SLOT(poll_mouse)]          = (void*)checked_poll_mouse;
	g_dispatch[API_SLOT(poll_mouse_px)]       = (void*)checked_poll_mouse_px;
	g_dispatch[API_SLOT(poll_keyboard)]       = (void*)checked_poll_keyboard;
	g_dispatch[API_SLOT(get_time)]            = (void*)checked_get_time;
	g_dispatch[API_SLOT(get_date)]            = (void*)checked_get_date;
	g_dispatch[API_SLOT(storage_describe)]    = (void*)checked_storage_describe;
	g_dispatch[API_SLOT(window_info)]         = (void*)checked_window_info;
	g_dispatch[API_SLOT(window_list)]         = (void*)checked_window_list;
	g_dispatch[API_SLOT(wait_event)]          = (void*)checked_wait_event;
	g_dispatch[API_SLOT(vfs_read)]            = (void*)checked_vfs_read;
	g_dispatch[API_SLOT(vfs_list)]            = (void*)checked_vfs_list;
	g_dispatch[API_SLOT(process_list)]        = (void*)checked_process_list;
	g_dispatch[API_SLOT(wallpaper_thumbnail)] = (void*)checked_wallpaper_thumbnail;
	g_dispatch[API_SLOT(sysinfo)]             = (void*)checked_sysinfo;
	g_dispatch[API_SLOT(ui_get_text)]         = (void*)checked_ui_get_text;
	g_dispatch[API_SLOT(program_argument)]    = (void*)checked_program_argument;
	g_dispatch[API_SLOT(clipboard_set)]       = (void*)checked_clipboard_set;
	g_dispatch[API_SLOT(clipboard_get)]       = (void*)checked_clipboard_get;
	g_dispatch[API_SLOT(display_modes)]       = (void*)checked_display_modes;
	g_dispatch[API_SLOT(display_get)]         = (void*)checked_display_get;
	g_dispatch[API_SLOT(file_dialog_result)]  = (void*)checked_file_dialog_result;
	g_dispatch[API_SLOT(net_info)]            = (void*)checked_net_info;
	g_dispatch[API_SLOT(net_resolve)]         = (void*)checked_net_resolve;
	g_dispatch[API_SLOT(net_send)]            = (void*)checked_net_send;
	g_dispatch[API_SLOT(net_receive)]         = (void*)checked_net_receive;
	g_dispatch[API_SLOT(device_list)]         = (void*)checked_device_list;
	/* ... read structures or pixel blocks of a known size ... */
	g_dispatch[API_SLOT(ui_set_image)]        = (void*)checked_ui_set_image;
	g_dispatch[API_SLOT(ui_menu)]             = (void*)checked_ui_menu;
	g_dispatch[API_SLOT(window_create)]       = (void*)checked_window_create;
	g_dispatch[API_SLOT(fb_blit_argb)]        = (void*)checked_blit;
	g_dispatch[API_SLOT(fb_blit_argb_scaled)] = (void*)checked_blit_scaled;

	/* ... and the ones only the kernel itself may use: they hand out
	 * kernel memory or reach the hardware directly */
	g_dispatch[API_SLOT(kmalloc)]                 = 0;
	g_dispatch[API_SLOT(kfree)]                   = 0;
	g_dispatch[API_SLOT(launch_app)]              = 0;
	g_dispatch[API_SLOT(register_launch_handler)] = 0;
	g_dispatch[API_SLOT(get_screen_buffer)]       = 0;
	g_dispatch[API_SLOT(vfs_read_file)]           = 0;   /* copies: vfs_read */
	g_dispatch[API_SLOT(vfs_get_file_list)]       = 0;   /* copies: vfs_list */
	g_dispatch[API_SLOT(draw_char)]               = 0;
	g_dispatch[API_SLOT(clear_screen)]            = 0;
	g_dispatch[API_SLOT(set_color)]               = 0;
	g_dispatch[API_SLOT(init_mouse)]              = 0;
	g_dispatch[API_SLOT(fb_draw_string_px)]       = 0;
	g_dispatch[API_SLOT(fb_draw_string_scaled)]   = 0;

	setup_pointer_args();
	setup_draw_calls();
}

uint32_t syscall_dispatch(uint32_t number, uint32_t argument_pointer) {
	uint32_t a[SYSCALL_MAX_ARGUMENTS];
	if (!readable(argument_pointer, sizeof(a)))
		process_fault_current("Bad system call arguments", 0, argument_pointer);
	memcpy(a, (const void*)argument_pointer, sizeof(a));

	if (number < SYSCALL_API_SLOTS) {
		syscall_function_t f = (syscall_function_t)g_dispatch[number];
		if (!f) return 0;
		/* Pointers the kernel will read must point into the program */
		uint8_t pointers = g_pointer_args[number];
		for (int i = 0; pointers; i++, pointers >>= 1)
			if ((pointers & 1) && a[i] && !vm_is_user_range(a[i], 1)) return 0;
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
