// SPDX-License-Identifier: GPL-2.0-only
#include <kernel/terminal.h>
#include <kernel/memory.h>
#include <kernel/framebuffer.h>
#include <kernel/debug_log.h>
#include <kernel/interrupts.h>
#include <kernel/net.h>
#include <kernel/usb.h>
#include <kernel/physical_memory.h>
#include <kernel/virtual_memory.h>
#include <kernel/scheduler.h>
#include <kernel/user_layout.h>
#include <stdint.h>

/* Multiboot1 info struct – only fields we need */
typedef struct {
    uint32_t flags;
    uint32_t mem_lower;
    uint32_t mem_upper;
    uint32_t boot_device;
    uint32_t cmdline;
    uint32_t mods_count;
    uint32_t mods_addr;
    uint32_t syms[4];
    uint32_t mmap_length;
    uint32_t mmap_addr;
    uint32_t drives_length;
    uint32_t drives_addr;
    uint32_t config_table;
    uint32_t boot_loader_name;
    uint32_t apm_table;
    uint32_t vbe_control_info;
    uint32_t vbe_mode_info;
    uint16_t vbe_mode;
    uint16_t vbe_interface_seg;
    uint16_t vbe_interface_off;
    uint16_t vbe_interface_len;
    uint64_t framebuffer_addr;        /* 0x58 */
    uint32_t framebuffer_pitch;       /* 0x60 */
    uint32_t framebuffer_width;       /* 0x64 */
    uint32_t framebuffer_height;      /* 0x68 */
    uint8_t  framebuffer_bpp;         /* 0x6C */
    uint8_t  framebuffer_type;        /* 0x6D */
    uint8_t  color_info[6];           /* 0x6E: red_pos,red_sz,grn_pos,grn_sz,blu_pos,blu_sz */
} __attribute__((packed)) multiboot_info_t;

#define MBI_FLAG_MEMORY (1u << 0)
#define MBI_FLAG_CMDLINE (1u << 2)
#define MBI_FLAG_MMAP   (1u << 6)
#define MBI_FLAG_FB     (1u << 12)

/* Multiboot1 memory map entry; `size` does not count itself */
typedef struct {
    uint32_t size;
    uint64_t base;
    uint64_t length;
    uint32_t type;
} __attribute__((packed)) mb1_mmap_entry_t;

/* Multiboot2 boot information: a sized header followed by 8-byte-aligned
 * tags. Tag type 8 carries the framebuffer (this is the only path a UEFI
 * bootloader hands us a screen on — there is no VBE under EFI). */
#define MB2_MAGIC       0x36D76289u
#define MB2_TAG_END     0
#define MB2_TAG_CMDLINE 1
#define MB2_TAG_MMAP    6
#define MB2_TAG_FB      8

typedef struct {
    uint32_t type;
    uint32_t size;
    uint64_t addr;
    uint32_t pitch;
    uint32_t width;
    uint32_t height;
    uint8_t  bpp;
    uint8_t  fb_type;            /* 1 = direct RGB */
    uint8_t  reserved[2];
} __attribute__((packed)) mb2_tag_fb_t;

typedef struct {
    uint32_t type;
    uint32_t size;
    uint32_t entry_size;
    uint32_t entry_version;
} __attribute__((packed)) mb2_tag_mmap_t;

typedef struct {
    uint64_t base;
    uint64_t length;
    uint32_t type;
    uint32_t reserved;
} __attribute__((packed)) mb2_mmap_entry_t;

/* Forward declarations of C++ system entry points */
void ritos_init_framework(void);
void ritos_launch_gui(void);

/* Framebuffer location, kept so paging can map it */
static uint32_t g_fb_physical = 0;
static uint32_t g_fb_bytes    = 0;

/* Screen size asked for on the kernel command line ("video=1366x768"),
 * 0 x 0 for the best the display offers */
static uint32_t g_want_w = 0, g_want_h = 0;

static uint32_t parse_number(const char** p) {
    uint32_t v = 0;
    while (**p >= '0' && **p <= '9') v = v * 10 + (uint32_t)(*(*p)++ - '0');
    return v;
}

static void parse_cmdline(const char* c) {
    if (!c) return;
    debug_log("cmdline: "); debug_log(c); debug_log("\n");
    for (; *c; c++) {
        const char* key = "video=";
        int k = 0;
        while (key[k] && c[k] == key[k]) k++;
        if (key[k]) continue;
        const char* p = c + k;
        uint32_t w = parse_number(&p);
        if (*p != 'x') continue;
        p++;
        uint32_t h = parse_number(&p);
        if (w >= 640 && h >= 480 && w <= 4096 && h <= 4096) { g_want_w = w; g_want_h = h; }
    }
}

static void try_fb_init(uint64_t addr, uint32_t pitch, uint32_t w, uint32_t h,
                        uint8_t bpp, uint8_t type) {
    debug_log("fb_addr="); debug_log_hex((uint32_t)addr);
    debug_log(" pitch="); debug_log_hex(pitch);
    debug_log(" w="); debug_log_hex(w);
    debug_log(" h="); debug_log_hex(h);
    debug_log(" bpp="); debug_log_hex(bpp);
    debug_log(" type="); debug_log_hex(type);
    debug_log("\n");
    /* The firmware often offers only small or 16-bit modes (VirtualBox
     * with little video memory, older BIOSes); a display controller we
     * know can do better */
    if (type == 1) fb_hw_set_mode(g_want_w, g_want_h, &w, &h, &pitch, &bpp);
    if (type == 1 && bpp >= 24) {
        fb_init(addr, pitch, w, h, bpp);
        if (fb_is_available()) {
            g_fb_physical = (uint32_t)addr;
            /* two pages: the display driver may page-flip; with a known
             * controller all of its memory (the screen size can change) */
            g_fb_bytes = pitch * h * 2;
            if (fb_hw_video_memory() > g_fb_bytes) g_fb_bytes = fb_hw_video_memory();
        }
        debug_log("fb_init done, fb_is_available=");
        debug_log_hex(fb_is_available()); debug_log("\n");
    }
}

static void add_memory_region(uint64_t base, uint64_t length, uint32_t firmware_type) {
    if (g_memory_region_count >= MAX_MEMORY_REGIONS || length == 0) return;
    memory_region_t* r = &g_memory_regions[g_memory_region_count++];
    r->base   = base;
    r->length = length;
    r->type   = firmware_type == 1 ? MEMORY_REGION_USABLE : MEMORY_REGION_RESERVED;
}

static void parse_multiboot1(multiboot_info_t* mbi) {
    debug_log("mbi_flags="); debug_log_hex(mbi->flags); debug_log("\n");
    if (mbi->flags & MBI_FLAG_CMDLINE) parse_cmdline((const char*)mbi->cmdline);
    if (mbi->flags & MBI_FLAG_FB) {
        try_fb_init(mbi->framebuffer_addr, mbi->framebuffer_pitch,
                    mbi->framebuffer_width, mbi->framebuffer_height,
                    mbi->framebuffer_bpp, mbi->framebuffer_type);
    } else {
        debug_log("no framebuffer flag in mbi\n");
    }

    if (mbi->flags & MBI_FLAG_MMAP) {
        uint32_t p   = mbi->mmap_addr;
        uint32_t end = mbi->mmap_addr + mbi->mmap_length;
        while (p < end) {
            mb1_mmap_entry_t* e = (mb1_mmap_entry_t*)p;
            add_memory_region(e->base, e->length, e->type);
            p += e->size + 4;
        }
    } else if (mbi->flags & MBI_FLAG_MEMORY) {
        /* Old loaders: only "KiB above 1 MiB" */
        add_memory_region(0x100000, (uint64_t)mbi->mem_upper * 1024, 1);
    }
}

static void parse_multiboot2(uint8_t* p) {
    debug_log("multiboot2 info\n");
    uint32_t total = *(uint32_t*)p;
    uint8_t* end = p + total;
    p += 8;                                   /* total_size + reserved */
    /* The command line first: it can choose the screen size */
    for (uint8_t* q = p; q + 8 <= end;) {
        uint32_t type = *(uint32_t*)q, size = *(uint32_t*)(q + 4);
        if (type == MB2_TAG_END || size < 8) break;
        if (type == MB2_TAG_CMDLINE) parse_cmdline((const char*)(q + 8));
        q += (size + 7) & ~7u;
    }
    while (p + 8 <= end) {
        uint32_t type = *(uint32_t*)p;
        uint32_t size = *(uint32_t*)(p + 4);
        if (type == MB2_TAG_END || size < 8) break;
        if (type == MB2_TAG_FB && size >= sizeof(mb2_tag_fb_t)) {
            mb2_tag_fb_t* fb = (mb2_tag_fb_t*)p;
            try_fb_init(fb->addr, fb->pitch, fb->width, fb->height,
                        fb->bpp, fb->fb_type);
        } else if (type == MB2_TAG_MMAP && size >= sizeof(mb2_tag_mmap_t)) {
            mb2_tag_mmap_t* tag = (mb2_tag_mmap_t*)p;
            uint8_t* e = p + sizeof(mb2_tag_mmap_t);
            while (tag->entry_size && e + tag->entry_size <= p + size) {
                mb2_mmap_entry_t* m = (mb2_mmap_entry_t*)e;
                add_memory_region(m->base, m->length, m->type);
                e += tag->entry_size;
            }
        }
        p += (size + 7) & ~7u;                /* tags are 8-aligned */
    }
}

/* Split RAM between the kernel heap and the page-frame pool, then turn on
 * paging. The heap keeps the identity-mapped area right after the kernel
 * image; every frame above it belongs to processes. */
static void memory_init(void) {
    uint32_t usable_top = 0;
    for (int i = 0; i < g_memory_region_count; i++) {
        const memory_region_t* r = &g_memory_regions[i];
        if (r->type != MEMORY_REGION_USABLE || r->base >= KERNEL_IDENTITY_END) continue;
        uint64_t end = r->base + r->length;
        if (end > KERNEL_IDENTITY_END) end = KERNEL_IDENTITY_END;
        if (end > usable_top) usable_top = (uint32_t)end;
    }
    if (usable_top == 0) usable_top = 64u * 1024 * 1024;   /* no map: assume 64 MiB */

    uint32_t heap_start = (uint32_t)heap_region_start();
    uint32_t share = usable_top > heap_start ? (usable_top - heap_start) / 2 : 0;
    /* Below 160 MiB every MiB counts: the kernel heap gets what it needs
     * (the screen's back buffer and some room), programs get the rest,
     * and the wallpaper is not kept pre-scaled */
    if (usable_top < 160u * 1024 * 1024 && fb_is_available()) {
        uint32_t screen = (uint32_t)fb_get_width() * (uint32_t)fb_get_height() * 4u;
        uint32_t need = screen + 7u * 1024 * 1024;
        if (need < share) share = need;
        fb_set_low_memory(1);
    }
    if (share < 12u * 1024 * 1024) share = 12u * 1024 * 1024;
    if (share > 64u * 1024 * 1024) share = 64u * 1024 * 1024;
    heap_set_limit(share);

    pmm_init((uint32_t)heap_region_end());
    vm_init(pmm_highest_address() ? pmm_highest_address() : usable_top);
    if (g_fb_physical) vm_map_device(g_fb_physical, g_fb_bytes);

    debug_log("memory: ");
    debug_log_decimal(pmm_total_bytes() / (1024 * 1024));
    debug_log(" MiB usable, kernel heap ");
    debug_log_decimal(share / (1024 * 1024));
    debug_log(" MiB, ");
    debug_log_decimal(pmm_free_bytes() / (1024 * 1024));
    debug_log(" MiB free for programs\n");
}

void kernel_main(uint32_t magic, void* mbi_ptr) {
    debug_log_init();
    debug_log("\nRitOS kernel_main\n");
    debug_log("magic="); debug_log_hex(magic); debug_log("\n");
    debug_log("mbi="); debug_log_hex((uint32_t)mbi_ptr); debug_log("\n");

    /* 1. Initialize heap first (fb_init needs kmalloc) */
    heap_init();

    /* 2. Framebuffer and memory map from the boot info */
    if (magic == 0x2BADB002 && mbi_ptr != 0) {
        parse_multiboot1((multiboot_info_t*)mbi_ptr);   /* BIOS / GRUB legacy */
    } else if (magic == MB2_MAGIC && mbi_ptr != 0) {
        parse_multiboot2((uint8_t*)mbi_ptr);            /* UEFI / GRUB EFI    */
    } else {
        debug_log("unknown boot magic / no mbi\n");
    }

    /* 3. CPU tables, interrupt controller, timer (interrupts still off) */
    interrupts_init();

    /* 4. Physical and virtual memory */
    memory_init();

    /* 5. Boot splash */
    if (fb_is_available()) {
        debug_log("drawing boot splash\n");
        fb_clear_back(0xFF0C0C0Cu);  /* near-black, Windows-style boot */

        /* Centered logo + loading dots */
        int sw = fb_get_width(), sh = fb_get_height();
        int tw = fb_text_width("RitOS", FB_FONT_H1);
        fb_draw_text("RitOS", (sw - tw) / 2, sh / 2 - 80, FB_FONT_H1, 0xFFFFFFFFu);

        /* Soft spinner dots */
        int dots_y = sh / 2 + 20;
        for (int i = 0; i < 5; i++)
            fb_fill_circle(sw / 2 - 28 + i * 14, dots_y, 3,
                           i == 2 ? 0xFFFFFFFFu : 0x60FFFFFFu);

        fb_flush();
        debug_log("boot splash done\n");
    } else {
        Terminal_init(g_sys_terminal);
        Terminal_set_color(g_sys_terminal,
            VGA_COLOR_LIGHT_GREEN | (VGA_COLOR_BLACK << 4));
        Terminal_writestring(g_sys_terminal, "RitOS booting...\n");
    }

    /* 6. Threads: this code becomes the "kernel" thread */
    scheduler_init();
    interrupts_enable();

    /* 7. Devices found on the PCI bus: network cards, USB controllers.
     * Their registers are mapped now, before any program's address space
     * is made (every space copies the kernel's mappings). */
    net_init();
    usb_init();

    debug_log("ritos_init_framework start\n");
    ritos_init_framework();
    debug_log("ritos_launch_gui start\n");
    ritos_launch_gui();             /* supervises the desktop; never returns */
    kernel_panic("The system supervisor stopped", "ritos_launch_gui returned.");
}
