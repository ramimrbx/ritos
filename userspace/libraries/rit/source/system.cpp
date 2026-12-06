// SPDX-License-Identifier: GPL-2.0-only
#include <rit/system.hpp>
#include <rit/virtual_filesystem.hpp>
#include <rit/rbx_format.h>
#include <kernel/terminal.h>
#include <kernel/mouse.h>
#include <kernel/power.h>
#include <kernel/keyboard.h>
#include <kernel/input_output.h>
#include <kernel/memory.h>
#include <kernel/framebuffer.h>
#include <kernel/fat_filesystem.h>
#include <kernel/interrupts.h>
#include <kernel/scheduler.h>
#include <kernel/virtual_memory.h>
#include <kernel/physical_memory.h>
#include <kernel/user_layout.h>
#include <kernel/window_server.h>
#include <kernel/syscall.h>
#include <kernel/ui_toolkit.h>
#include <kernel/file_dialog.h>
#include <kernel/net.h>
#include <kernel/devices.h>
#include <kernel/string.h>

namespace rit {

void System::print(const char* text) {
	Terminal_writestring(g_sys_terminal, text);
}

void System::print(const String& text) {
	Terminal_writestring(g_sys_terminal, text.c_str());
}

void System::println(const char* text) {
	Terminal_writestring(g_sys_terminal, text);
	Terminal_putchar(g_sys_terminal, '\n');
}

void System::println(const String& text) {
	Terminal_writestring(g_sys_terminal, text.c_str());
	Terminal_putchar(g_sys_terminal, '\n');
}

void System::clear_screen() {
	if (fb_is_available()) {
		fb_clear_back(0xFF000000u);
		fb_flush();
	} else {
		Terminal_clear(g_sys_terminal);
	}
}

void System::set_color(Color fg, Color bg) {
	uint8_t color_byte = (uint8_t)fg | ((uint8_t)bg << 4);
	Terminal_set_color(g_sys_terminal, color_byte);
}

void System::draw_char(char c, Color fg, Color bg, int x, int y) {
	if (fb_is_available()) {
		fb_draw_char_grid(c, (uint8_t)fg, (uint8_t)bg, x, y);
	} else {
		uint8_t color_byte = (uint8_t)fg | ((uint8_t)bg << 4);
		Terminal_putentryat(g_sys_terminal, c, color_byte, x, y);
	}
}

void System::init_mouse() {
	mouse_init();
}

bool System::poll_mouse(int& x, int& y, uint8_t& buttons) {
	MouseState state;
	if (mouse_poll(&state)) {
		x = state.x;
		y = state.y;
		buttons = state.buttons;
		return true;
	}
	return false;
}

bool System::poll_mouse_px(int& x, int& y, uint8_t& buttons) {
	MouseState state;
	if (mouse_poll(&state)) {
		x = state.pixel_x;
		y = state.pixel_y;
		buttons = state.buttons;
		return true;
	}
	return false;
}

void System::shutdown() {
	sys_shutdown();
}

void System::reboot() {
	sys_reboot();
}

static uint8_t get_rtc_register(uint8_t reg) {
	outb(0x70, reg);
	return inb(0x71);
}

bool System::poll_keyboard(char& out_char) {
	return keyboard_poll(&out_char);
}

size_t System::get_heap_usage() {
	return ::get_heap_usage();
}

void System::get_time(int& hour, int& min, int& sec) {
	// Wait until RTC update is not in progress
	outb(0x70, 0x0A);
	while (inb(0x71) & 0x80) {
		// Wait
	}
	sec = get_rtc_register(0x00);
	min = get_rtc_register(0x02);
	hour = get_rtc_register(0x04);

	uint8_t registerB = get_rtc_register(0x0B);

	// Convert BCD to binary if necessary
	if (!(registerB & 4)) {
		sec = (sec & 0x0F) + ((sec / 16) * 10);
		min = (min & 0x0F) + ((min / 16) * 10);
		hour = ((hour & 0x0F) + (((hour & 0x70) / 16) * 10)) | (hour & 0x80);
	}

	// Convert 12-hour clock to 24-hour if necessary
	if (!(registerB & 2) && (hour & 0x80)) {
		hour = ((hour & 0x7F) + 12) % 24;
	}
}

void System::get_date(int& year, int& month, int& day) {
	// Wait until RTC update is not in progress
	outb(0x70, 0x0A);
	while (inb(0x71) & 0x80) {
		// Wait
	}
	day = get_rtc_register(0x07);
	month = get_rtc_register(0x08);
	year = get_rtc_register(0x09);

	uint8_t registerB = get_rtc_register(0x0B);

	// Convert BCD to binary if necessary
	if (!(registerB & 4)) {
		day = (day & 0x0F) + ((day / 16) * 10);
		month = (month & 0x0F) + ((month / 16) * 10);
		year = (year & 0x0F) + ((year / 16) * 10);
	}
	/* The clock chip keeps two digits; programs get the full year */
	if (year < 100) year += 2000;
}

void System::enable_double_buffer(bool enable) {
	if (!fb_is_available())
		Terminal_enable_double_buffer(g_sys_terminal, enable ? 1 : 0);
}

void System::flush() {
	if (fb_is_available()) fb_flush();
	else Terminal_flush(g_sys_terminal);
}

/* ── Framebuffer pixel API – kernel-side implementations ─────────────── */
void System::fb_fill_rect(int x, int y, int w, int h, uint32_t argb)
    { ::fb_fill_rect(x, y, w, h, argb); }
void System::fb_fill_rect_blend(int x, int y, int w, int h, uint32_t argb)
    { ::fb_fill_rect_blend(x, y, w, h, argb); }
void System::fb_blit_argb(const uint32_t* p, int x, int y, int w, int h)
    { ::fb_blit_argb(p, x, y, w, h); }
void System::fb_draw_string_px(const char* t, uint32_t fg, uint32_t bg,
                               int x, int y, int tb)
    { ::fb_draw_string(t, fg, bg, x, y, tb); }
void System::fb_fill_grad_v(int x, int y, int w, int h, uint32_t top, uint32_t bot)
    { ::fb_fill_grad_v(x, y, w, h, top, bot); }
void System::fb_fill_grad_h(int x, int y, int w, int h, uint32_t l, uint32_t r)
    { ::fb_fill_grad_h(x, y, w, h, l, r); }
void System::fb_fill_rounded_rect(int x, int y, int w, int h, int r, uint32_t argb)
    { ::fb_fill_rounded_rect(x, y, w, h, r, argb); }
void System::fb_fill_circle(int cx, int cy, int r, uint32_t argb)
    { ::fb_fill_circle(cx, cy, r, argb); }
void System::fb_draw_hline_px(int x, int y, int w, uint32_t argb)
    { ::fb_draw_hline(x, y, w, argb); }
void System::fb_blit_argb_scaled(const uint32_t* src, int sw, int sh,
                                 int dx, int dy, int dw, int dh)
    { ::fb_blit_argb_scaled(src, sw, sh, dx, dy, dw, dh); }
void System::fb_draw_string_scaled(const char* t, uint32_t fg, int x, int y, int s)
    { ::fb_draw_string_scaled(t, fg, x, y, s); }
int  System::fb_draw_wallpaper() { return ::fb_draw_wallpaper(); }
void System::fb_draw_text(const char* t, int x, int y, int font, uint32_t argb)
    { ::fb_draw_text(t, x, y, font, argb); }
int  System::api_version() { return RITOS_API_VERSION; }
int  System::theme_get() { return ui_get_theme(); }
int  System::fb_text_width(const char* t, int font)
    { return ::fb_text_width(t, font); }
int  System::fb_font_height(int font) { return ::fb_font_height(font); }
void System::fb_stroke_rounded_rect(int x, int y, int w, int h, int r, uint32_t argb)
    { ::fb_stroke_rounded_rect(x, y, w, h, r, argb); }
void System::fb_shadow_rounded_rect(int x, int y, int w, int h, int r, int blur, uint32_t argb)
    { ::fb_shadow_rounded_rect(x, y, w, h, r, blur, argb); }
void System::fb_flush_px() { ::fb_flush(); }
int  System::fb_get_width()  { return ::fb_get_width(); }
int  System::fb_get_height() { return ::fb_get_height(); }
int  System::fb_is_avail()   { return ::fb_is_available(); }

/* Validate an .rbx file and copy its image into the active address space.
 * Programs live in the user image area; the pages are created on demand,
 * so a program can only ever overwrite its own memory. Returns the entry
 * point, or 0 if the file is missing, damaged or would land elsewhere.
 * expected_type 0 accepts any type. */
static uint32_t load_image(const char* filepath, int expected_type) {
	int length = 0;
	const char* file_data = VFS::read_file(filepath, &length);
	if (!file_data || (uint32_t)length < sizeof(rbx_header_t)) {
		return 0;
	}

	const rbx_header_t* header = (const rbx_header_t*)file_data;

	// Validate the executable before touching memory: magic, format
	// version, target CPU, header layout, payload bounds, and integrity.
	if (header->magic[0] != 'R' || header->magic[1] != 'B' ||
	    header->magic[2] != 'X' || header->magic[3] != RBX_MAGIC[3]) {
		return 0;
	}
	if (header->version != RBX_VERSION)              return 0;
	if (header->arch != RBX_ARCH_X86)                return 0;
	if (header->header_size != sizeof(rbx_header_t)) return 0;
	if (expected_type && header->type != expected_type) return 0;
	if (header->code_size > (uint32_t)length - sizeof(rbx_header_t)) return 0;
	if (header->entry_point < header->load_addr ||
	    header->entry_point >= header->load_addr + header->code_size) return 0;

	uint32_t image_size = header->code_size + header->bss_size;
	if (image_size < header->code_size) return 0;            /* overflow */
	if (header->load_addr < USER_IMAGE_BASE ||
	    image_size > USER_IMAGE_END - header->load_addr) return 0;

	const uint8_t* src = (const uint8_t*)(file_data + sizeof(rbx_header_t));
	if (rbx_checksum(src, header->code_size) != header->checksum) {
		return 0;
	}

	// Back the image with pages of the current process
	if (!vm_map_user(vm_active_space(), header->load_addr, image_size, 1)) {
		return 0;
	}

	// Place the image at its load address
	uint8_t* dest = (uint8_t*)header->load_addr;
	for (uint32_t i = 0; i < header->code_size; i++) {
		dest[i] = src[i];
	}

	// Clear BSS
	uint8_t* bss = dest + header->code_size;
	for (uint32_t i = 0; i < header->bss_size; i++) {
		bss[i] = 0;
	}

	return header->entry_point;
}

void* System::load_rbx(const char* filepath) {
	/* Only a program can load modules into itself */
	if (!scheduler_current_is_user()) return nullptr;
	return (void*)load_image(filepath, 0);
}

} // namespace rit

// API C functions wrapper implementation
static void api_print(const char* text) { rit::System::print(text); }
static void api_println(const char* text) { rit::System::println(text); }
static void api_clear_screen() { rit::System::clear_screen(); }
static void api_set_color(uint8_t fg, uint8_t bg) { rit::System::set_color((rit::Color)fg, (rit::Color)bg); }
static void api_draw_char(char c, uint8_t fg, uint8_t bg, int x, int y) { rit::System::draw_char(c, (rit::Color)fg, (rit::Color)bg, x, y); }
static void api_init_mouse() { rit::System::init_mouse(); }
static int api_poll_mouse(int* x, int* y, uint8_t* buttons) { return rit::System::poll_mouse(*x, *y, *buttons) ? 1 : 0; }
static int api_poll_mouse_px(int* x, int* y, uint8_t* buttons) { return rit::System::poll_mouse_px(*x, *y, *buttons) ? 1 : 0; }
static void api_shutdown() { rit::System::shutdown(); }
static void api_reboot() { rit::System::reboot(); }
static int api_poll_keyboard(char* out_char) { return rit::System::poll_keyboard(*out_char) ? 1 : 0; }
static size_t api_get_heap_usage() { return rit::System::get_heap_usage(); }
static void api_get_time(int* hour, int* min, int* sec) { rit::System::get_time(*hour, *min, *sec); }
static void api_get_date(int* year, int* month, int* day) { rit::System::get_date(*year, *month, *day); }

static int api_vfs_exists(const char* name) { return rit::VFS::exists(name) ? 1 : 0; }
static int api_vfs_create_file(const char* name, const char* content, int length) { return rit::VFS::create_file(name, content, length) ? 1 : 0; }
static const char* api_vfs_read_file(const char* name, int* out_length) { return rit::VFS::read_file(name, out_length); }
static int api_vfs_write_file(const char* name, const char* content, int length) { return rit::VFS::write_file(name, content, length) ? 1 : 0; }
static int api_vfs_delete_file(const char* name) { return rit::VFS::delete_file(name) ? 1 : 0; }
static int api_vfs_rename_file(const char* old_name, const char* new_name) { return rit::VFS::rename_file(old_name, new_name) ? 1 : 0; }
static int api_vfs_get_file_list(const char* names[], int max_files) { return rit::VFS::get_file_list(names, max_files); }

extern "C" void* kmalloc(size_t size);
extern "C" void kfree(void* ptr);

static void (*s_launch_app_cb)(const char* title) = nullptr;

namespace rit {
void System::launch_app(const char* title) {
	if (s_launch_app_cb) {
		s_launch_app_cb(title);
	}
}
void System::set_launch_app_handler(void (*handler)(const char* title)) {
	s_launch_app_cb = handler;
}
}

static void api_enable_double_buffer(int enable) { rit::System::enable_double_buffer(enable != 0); }
static void api_flush() { rit::System::flush(); }
static void* api_load_rbx(const char* filepath) { return rit::System::load_rbx(filepath); }
static void* api_kmalloc(size_t size) { return kmalloc(size); }
static void api_kfree(void* ptr) { kfree(ptr); }
static void api_launch_app(const char* title) { rit::System::launch_app(title); }
static void api_register_launch_handler(void (*handler)(const char* title)) { rit::System::set_launch_app_handler(handler); }
static uint16_t* api_get_screen_buffer() { return g_sys_terminal->buffer; }

/* fb pixel wrappers */
static void api_fb_fill_rect(int x,int y,int w,int h,uint32_t c) { ::fb_fill_rect(x,y,w,h,c); }
static void api_fb_fill_rect_blend(int x,int y,int w,int h,uint32_t c) { ::fb_fill_rect_blend(x,y,w,h,c); }
static void api_fb_blit_argb(const uint32_t* p,int x,int y,int w,int h) { ::fb_blit_argb(p,x,y,w,h); }
static void api_fb_draw_string_px(const char* t,uint32_t fg,uint32_t bg,int x,int y,int tb) { ::fb_draw_string(t,fg,bg,x,y,tb); }
static void api_fb_fill_grad_v(int x,int y,int w,int h,uint32_t t,uint32_t b) { ::fb_fill_grad_v(x,y,w,h,t,b); }
static void api_fb_fill_grad_h(int x,int y,int w,int h,uint32_t l,uint32_t r) { ::fb_fill_grad_h(x,y,w,h,l,r); }
static void api_fb_fill_rounded_rect(int x,int y,int w,int h,int r,uint32_t c) { ::fb_fill_rounded_rect(x,y,w,h,r,c); }
static void api_fb_fill_circle(int cx,int cy,int r,uint32_t c) { ::fb_fill_circle(cx,cy,r,c); }
static void api_fb_draw_hline_px(int x,int y,int w,uint32_t c) { ::fb_draw_hline(x,y,w,c); }
static void api_fb_blit_argb_scaled(const uint32_t* p,int sw,int sh,int dx,int dy,int dw,int dh) { ::fb_blit_argb_scaled(p,sw,sh,dx,dy,dw,dh); }
static void api_fb_draw_string_scaled(const char* t,uint32_t fg,int x,int y,int s) { ::fb_draw_string_scaled(t,fg,x,y,s); }
static int  api_fb_draw_wallpaper() { return ::fb_draw_wallpaper(); }
static void api_fb_flush_px() { ::fb_flush(); }
static int  api_fb_get_width()  { return ::fb_get_width(); }
static int  api_fb_get_height() { return ::fb_get_height(); }
static int  api_fb_is_available() { return ::fb_is_available(); }

/* ── Real storage: import/export between the disk and the VFS ─────────── */

struct StorageFileEntry { char name[16]; uint32_t size; };
static StorageFileEntry g_storage_listing[32];
static int g_storage_listing_count = 0;

static void storage_collect_callback(const char* name, uint32_t size, void* user) {
	(void)user;
	if (g_storage_listing_count >= 32) return;
	StorageFileEntry& e = g_storage_listing[g_storage_listing_count++];
	int i = 0;
	while (name[i] && i < 15) { e.name[i] = name[i]; i++; }
	e.name[i] = '\0';
	e.size = size;
}

static int api_storage_describe(char* out, int out_max) {
	return fat_volume_description(out, out_max);
}

static int api_storage_import(void) {
	/* Two phases: the FAT driver's sector buffers are not reentrant, so
	 * collect the listing first, then read each file. */
	g_storage_listing_count = 0;
	int total = fat_list_root_directory(storage_collect_callback, nullptr);
	if (total < 0) return -1;

	int imported = 0;
	for (int f = 0; f < g_storage_listing_count; f++) {
		if (g_storage_listing[f].size > 65535) continue; /* VFS file limit */
		char* buffer = (char*)kmalloc(65536);
		if (!buffer) break;
		uint32_t got = 0;
		if (fat_read_file(g_storage_listing[f].name, buffer, 65536, &got)) {
			char path[64];
			const char* prefix = "/volumes/disk/";
			int p = 0;
			while (prefix[p]) { path[p] = prefix[p]; p++; }
			int n = 0;
			while (g_storage_listing[f].name[n] && p < 63) path[p++] = g_storage_listing[f].name[n++];
			path[p] = '\0';
			rit::VFS::create_file(path, buffer, (int)got);
			imported++;
		}
		kfree(buffer);
	}
	return imported;
}

static int api_storage_export(const char* vfs_path) {
	int length = 0;
	const char* data = rit::VFS::read_file(vfs_path, &length);
	if (!data || length <= 0) return 0;
	/* The on-disk name is the path's last component */
	const char* base = vfs_path;
	for (const char* c = vfs_path; *c; c++) if (*c == '/') base = c + 1;
	if (!*base) return 0;
	return fat_write_file(base, data, (uint32_t)length);
}

static int api_storage_delete(const char* name) {
	return fat_delete_file(name);
}

static int api_storage_rename(const char* old_name, const char* new_name) {
	return fat_rename_file(old_name, new_name);
}

static void api_fb_set_cursor_image(const uint32_t* argb, int w, int h) {
	::fb_set_cursor_image(argb, w, h);
}
static void api_fb_set_cursor_pos(int x, int y) {
	::fb_set_cursor_pos(x, y);
}

static void api_fb_draw_text(const char* t, int x, int y, int font, uint32_t argb)
	{ ::fb_draw_text(t, x, y, font, argb); }
static int  api_fb_text_width(const char* t, int font)
	{ return ::fb_text_width(t, font); }
static int  api_fb_font_height(int font)
	{ return ::fb_font_height(font); }
static void api_fb_stroke_rounded_rect(int x, int y, int w, int h, int r, uint32_t argb)
	{ ::fb_stroke_rounded_rect(x, y, w, h, r, argb); }
static void api_fb_shadow_rounded_rect(int x, int y, int w, int h, int r, int blur, uint32_t argb)
	{ ::fb_shadow_rounded_rect(x, y, w, h, r, blur, argb); }

/* ── Time, scheduling and system information (API version 2) ─────────── */
static uint32_t api_uptime_ms() { return timer_milliseconds(); }
static void api_sleep_ms(uint32_t ms) { scheduler_sleep_ms(ms); }
static int  api_wait_for_input(uint32_t timeout_ms) { return scheduler_wait_input(timeout_ms); }
static uint32_t api_memory_total() { return pmm_total_bytes(); }
static uint32_t api_memory_free() { return pmm_free_bytes(); }
static uint32_t api_cpu_load_permille() {
	uint32_t idle = scheduler_idle_permille();
	return idle > 1000 ? 0 : 1000 - idle;
}
static int api_process_count() { return process_count(); }

/* ── Programs (API version 3) ──────────────────────────────────────────── */

static bool same(const char* a, const char* b) {
	int i = 0;
	while (a[i] && a[i] == b[i]) i++;
	return a[i] == b[i];
}

/* App names used by shortcuts, the terminal and older programs */
static const char* resolve_program(const char* name) {
	static const struct { const char* name; const char* path; } k_apps[] = {
		{ "Calculator",     "/system/executables/calculator.rbx" },
		{ "Calc",           "/system/executables/calculator.rbx" },
		{ "Text Editor",    "/system/executables/text_editor.rbx" },
		{ "Editor",         "/system/executables/text_editor.rbx" },
		{ "File Explorer",  "/system/executables/file_manager.rbx" },
		{ "File Manager",   "/system/executables/file_manager.rbx" },
		{ "Files",          "/system/executables/file_manager.rbx" },
		{ "Clock",          "/system/executables/clock.rbx" },
		{ "Calendar",       "/system/executables/calendar.rbx" },
		{ "Calen",          "/system/executables/calendar.rbx" },
		{ "Settings",       "/system/executables/settings.rbx" },
		{ "Config",         "/system/executables/settings.rbx" },
		{ "Terminal",       "/system/executables/terminal.rbx" },
		{ "Term",           "/system/executables/terminal.rbx" },
		{ "System Monitor", "/system/executables/system_monitor.rbx" },
		{ "Monitor",        "/system/executables/system_monitor.rbx" },
		{ "Image Viewer",   "/system/executables/image_viewer.rbx" },
		{ "ImgView",        "/system/executables/image_viewer.rbx" },
		{ "Browser",        "/system/executables/browser.rbx" },
		{ "Web Browser",    "/system/executables/browser.rbx" },
		{ "browser",        "/system/executables/browser.rbx" },
	};
	if (!name) return nullptr;
	if (name[0] == '/') return name;
	for (unsigned i = 0; i < sizeof(k_apps) / sizeof(k_apps[0]); i++)
		if (same(name, k_apps[i].name)) return k_apps[i].path;
	return nullptr;
}

static int api_spawn(const char* name_or_path) {
	const char* path = resolve_program(name_or_path);
	if (!path || !rit::VFS::exists(path)) return -1;
	/* One window per app: a running app comes to the front instead */
	int running = process_find_by_program(path);
	if (running > 0) {
		/* (a program that is still starting has no window to show yet) */
		window_activate_program(running);
		return running;
	}
	return process_spawn(path, 0);
}

static void api_exit_program(int code) { process_exit_current(code); }

static int api_spawn_with(const char* name_or_path, const char* argument) {
	const char* path = resolve_program(name_or_path);
	if (!path || !rit::VFS::exists(path)) return -1;
	char copy[256];
	int i = 0;
	if (argument) while (argument[i] && i < 255) { copy[i] = argument[i]; i++; }
	copy[i] = '\0';
	return process_spawn(path, copy);
}

static int api_program_argument(char* out, int max) { return process_get_argument(out, max); }

/* ── Version 5: theme, clipboard, display ─────────────────────────────── */

extern "C" void shell_restart(void);

static int  api_theme_get() { return ui_get_theme(); }
static void api_theme_set(int dark) { ui_set_theme(dark ? 1 : 0); }

static int api_display_modes(ritos_display_mode* out, int max) {
	int widths[16], heights[16];
	int n = fb_display_modes(widths, heights, max < 16 ? max : 16);
	for (int i = 0; i < n; i++) { out[i].width = widths[i]; out[i].height = heights[i]; out[i].scale = 0; }
	return n;
}

static int api_display_get(ritos_display_mode* out) {
	fb_display_get(&out->width, &out->height, &out->scale);
	return 1;
}

static int api_display_set(int width, int height, int scale) {
	int ow, oh, os;
	fb_display_get(&ow, &oh, &os);
	if (width <= 0 || height <= 0) { width = ow; height = oh; }
	if (width == ow && height == oh && scale == os) return 1;
	if (!fb_display_set(width, height, scale)) return 0;
	window_server_screen_changed();
	/* The desktop lays itself out for the screen when it starts */
	shell_restart();
	return 1;
}

/* ── Version 4: copied file access, processes, wallpapers ─────────────── */

static bool starts_with(const char* s, const char* prefix) {
	if (!prefix) return true;
	while (*prefix) if (*s++ != *prefix++) return false;
	return true;
}

static int api_vfs_size(const char* path) {
	if (!path) return -1;
	int length = 0;
	const char* data = rit::VFS::read_file(path, &length);
	return data ? length : -1;
}

/* Copies a file into the program's buffer: up to max bytes, then a
 * terminating zero if there is room. Returns the file's full length. */
static int api_vfs_read(const char* path, char* buffer, int max) {
	if (!path || !buffer || max <= 0) return -1;
	int length = 0;
	const char* data = rit::VFS::read_file(path, &length);
	if (!data) return -1;
	int n = length < max ? length : max;
	if (n > 0) memcpy(buffer, data, (size_t)n);
	if (n < max) buffer[n] = '\0';
	return length;
}

/* Names of files whose path starts with prefix, each in a name_size slot */
static int api_vfs_list(const char* prefix, char* names, int name_size, int max) {
	static const char* all[256];
	int total = rit::VFS::get_file_list(all, 256);
	int n = 0;
	for (int i = 0; i < total && n < max; i++) {
		if (!starts_with(all[i], prefix)) continue;
		char* slot = names + n * name_size;
		int k = 0;
		while (all[i][k] && k < name_size - 1) { slot[k] = all[i][k]; k++; }
		slot[k] = '\0';
		n++;
	}
	return n;
}

static int api_process_list(ritos_process_info* out, int max) {
	static ritos_process_info_k list[64];
	static ritos_window_entry windows[64];
	if (max > 64) max = 64;
	int n = process_info_list(list, max);
	int wn = window_list(windows, 64);
	for (int i = 0; i < n; i++) {
		out[i].pid = list[i].pid;
		int k = 0;
		while (list[i].name[k] && k < 31) { out[i].name[k] = list[i].name[k]; k++; }
		out[i].name[k] = '\0';
		out[i].memory_kb = list[i].memory_kb;
		out[i].windows = 0;
		for (int w = 0; w < wn; w++) if (windows[w].pid == list[i].pid) out[i].windows++;
	}
	return n;
}

static int api_process_kill(int pid) {
	if (pid <= 1) return 0;          /* the desktop stays */
	return process_terminate(pid);
}

static int  api_wallpaper_count() { return fb_wallpaper_count(); }
static int  api_wallpaper_get() { return fb_wallpaper_selected(); }
static void api_wallpaper_set(int index) {
	if (index == fb_wallpaper_selected()) return;
	fb_select_wallpaper(index);
	window_broadcast_settings();
}
static int api_wallpaper_thumbnail(int index, uint32_t* out, int w, int h) {
	if (index < 0 || index >= fb_wallpaper_count()) return 0;
	fb_wallpaper_thumbnail(index, out, w, h);
	return 1;
}

static int api_sysinfo(ritos_sysinfo* out) {
	out->memory_total = pmm_total_bytes();
	out->memory_free = pmm_free_bytes();
	uint32_t idle = scheduler_idle_permille();
	out->cpu_load_permille = idle > 1000 ? 0 : 1000 - idle;
	out->uptime_ms = timer_milliseconds();
	out->processes = process_count();
	out->screen_width = fb_screen_width();
	out->screen_height = fb_screen_height();
	const char* v = "0.8.0";
	int i = 0;
	while (v[i] && i < 15) { out->version[i] = v[i]; i++; }
	out->version[i] = '\0';
	return 1;
}

static void api_fb_draw_line(int x0, int y0, int x1, int y1, int t, uint32_t c) { ::fb_draw_line(x0, y0, x1, y1, t, c); }
static void api_fb_clear(uint32_t c) { ::fb_clear(c); }

static int api_net_info(ritos_net_info* out) {
	static_assert(sizeof(ritos_net_info) == sizeof(net_info_t), "net info layouts differ");
	return net_info(reinterpret_cast<net_info_t*>(out));
}

static const RitOS_API g_api_table = {
	.version = RITOS_API_VERSION,
	.print = api_print,
	.println = api_println,
	.clear_screen = api_clear_screen,
	.set_color = api_set_color,
	.draw_char = api_draw_char,
	.init_mouse = api_init_mouse,
	.poll_mouse = api_poll_mouse,
	.shutdown = api_shutdown,
	.reboot = api_reboot,
	.poll_keyboard = api_poll_keyboard,
	.get_heap_usage = api_get_heap_usage,
	.get_time = api_get_time,
	.get_date = api_get_date,
	.vfs_exists = api_vfs_exists,
	.vfs_create_file = api_vfs_create_file,
	.vfs_read_file = api_vfs_read_file,
	.vfs_write_file = api_vfs_write_file,
	.vfs_delete_file = api_vfs_delete_file,
	.vfs_rename_file = api_vfs_rename_file,
	.vfs_get_file_list = api_vfs_get_file_list,
	.enable_double_buffer = api_enable_double_buffer,
	.flush = api_flush,
	.load_rbx = api_load_rbx,
	.kmalloc = api_kmalloc,
	.kfree = api_kfree,
	.launch_app = api_launch_app,
	.register_launch_handler = api_register_launch_handler,
	.get_screen_buffer = api_get_screen_buffer,
	.fb_fill_rect = api_fb_fill_rect,
	.fb_fill_rect_blend = api_fb_fill_rect_blend,
	.fb_blit_argb = api_fb_blit_argb,
	.fb_draw_string_px = api_fb_draw_string_px,
	.fb_fill_grad_v = api_fb_fill_grad_v,
	.fb_fill_grad_h = api_fb_fill_grad_h,
	.fb_fill_rounded_rect = api_fb_fill_rounded_rect,
	.fb_fill_circle = api_fb_fill_circle,
	.fb_draw_hline_px = api_fb_draw_hline_px,
	.fb_flush_px = api_fb_flush_px,
	.fb_get_width = api_fb_get_width,
	.fb_get_height = api_fb_get_height,
	.fb_is_available = api_fb_is_available,
	.poll_mouse_px = api_poll_mouse_px,
	.storage_describe = api_storage_describe,
	.storage_import = api_storage_import,
	.storage_export = api_storage_export,
	.fb_blit_argb_scaled = api_fb_blit_argb_scaled,
	.fb_draw_string_scaled = api_fb_draw_string_scaled,
	.fb_draw_wallpaper = api_fb_draw_wallpaper,
	.fb_set_cursor_image = api_fb_set_cursor_image,
	.fb_set_cursor_pos = api_fb_set_cursor_pos,
	.storage_delete = api_storage_delete,
	.storage_rename = api_storage_rename,
	.fb_draw_text = api_fb_draw_text,
	.fb_text_width = api_fb_text_width,
	.fb_font_height = api_fb_font_height,
	.fb_stroke_rounded_rect = api_fb_stroke_rounded_rect,
	.fb_shadow_rounded_rect = api_fb_shadow_rounded_rect,
	.uptime_ms = api_uptime_ms,
	.sleep_ms = api_sleep_ms,
	.wait_for_input = api_wait_for_input,
	.memory_total = api_memory_total,
	.memory_free = api_memory_free,
	.cpu_load_permille = api_cpu_load_permille,
	.process_count = api_process_count,
	.window_create = window_create,
	.window_destroy = window_destroy,
	.window_info = window_info,
	.window_begin_paint = window_begin_paint,
	.window_present = window_present,
	.window_set_state = window_set_state,
	.window_set_title = window_set_title,
	.window_move = window_move,
	.window_list = window_list,
	.wait_event = window_wait_event,
	.spawn = api_spawn,
	.exit_program = api_exit_program,
	.vfs_read = api_vfs_read,
	.vfs_size = api_vfs_size,
	.vfs_list = api_vfs_list,
	.process_list = api_process_list,
	.process_kill = api_process_kill,
	.fb_draw_line = api_fb_draw_line,
	.fb_clear = api_fb_clear,
	.wallpaper_count = api_wallpaper_count,
	.wallpaper_get = api_wallpaper_get,
	.wallpaper_set = api_wallpaper_set,
	.wallpaper_thumbnail = api_wallpaper_thumbnail,
	.sysinfo = api_sysinfo,
	.ui_window_create = ui_window_create,
	.ui_create = ui_create,
	.ui_destroy = ui_destroy,
	.ui_set = ui_set,
	.ui_get = ui_get,
	.ui_set_text = ui_set_text,
	.ui_append_text = ui_append_text,
	.ui_get_text = ui_get_text,
	.ui_list_add = ui_list_add,
	.ui_set_image = ui_set_image,
	.ui_canvas_begin = ui_canvas_begin,
	.ui_canvas_end = ui_canvas_end,
	.ui_menu = ui_menu,
	.ui_dialog = ui_dialog,
	.spawn_with = api_spawn_with,
	.program_argument = api_program_argument,
	.theme_get = api_theme_get,
	.theme_set = api_theme_set,
	.clipboard_set = ui_clipboard_set,
	.clipboard_get = ui_clipboard_get,
	.display_modes = api_display_modes,
	.display_get = api_display_get,
	.display_set = api_display_set,
	.file_dialog = file_dialog_open,
	.file_dialog_result = file_dialog_result,
	.file_dialog_reply = file_dialog_reply,
	.net_info = api_net_info,
	.net_resolve = net_resolve,
	.net_connect = net_connect,
	.net_send = net_send,
	.net_receive = net_receive,
	.net_close = net_close,
	.net_ping = net_ping,
	.device_list = device_list,
};

namespace rit {
const RitOS_API* System::get_api_table() {
	return &g_api_table;
}
}

/* Raw contents of a file, for the kernel's own use (window icons) */
extern "C" const char* kernel_vfs_data(const char* path, int* length) {
	return rit::VFS::read_file(path, length);
}

/* Used by the process loader in the kernel core */
extern "C" uint32_t program_load_image(const char* path, int expected_type) {
	return rit::load_image(path, expected_type);
}
