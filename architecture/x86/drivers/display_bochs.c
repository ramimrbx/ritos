// SPDX-License-Identifier: GPL-2.0-only
/*
 * Bochs/QEMU display controller (BGA / VBE_DISPI) — page-flip presenter.
 *
 * QEMU's std VGA, Bochs, and VirtualBox expose this register interface on
 * I/O ports 0x1CE/0x1CF regardless of whether the firmware that set the
 * mode was a legacy VGA BIOS (BIOS boot) or the EFI GOP driver (UEFI
 * boot). We re-program the already-running mode with a doubled virtual
 * height, which gives the kernel two full screens of VRAM to flip
 * between: fb_flush copies the frame into the hidden page and moves the
 * scanout origin atomically, so a frame can never appear half-drawn.
 *
 * It also picks the screen size: firmware often offers only small modes
 * (VirtualBox's BIOS stops short of most wide-screen sizes), while the
 * controller itself can show any size its video memory holds.
 *
 * On hardware without this controller detection fails and the portable
 * framebuffer core keeps the firmware's mode and falls back to plain
 * dirty-rect copies.
 */
#include <kernel/debug_log.h>
#include <kernel/framebuffer.h>
#include <kernel/input_output.h>

#define DISPI_IOPORT_INDEX  0x01CE
#define DISPI_IOPORT_DATA   0x01CF

#define DISPI_INDEX_ID          0x0
#define DISPI_INDEX_XRES        0x1
#define DISPI_INDEX_YRES        0x2
#define DISPI_INDEX_BPP         0x3
#define DISPI_INDEX_ENABLE      0x4
#define DISPI_INDEX_VIRT_WIDTH  0x6
#define DISPI_INDEX_VIRT_HEIGHT 0x7
#define DISPI_INDEX_X_OFFSET    0x8
#define DISPI_INDEX_Y_OFFSET    0x9
#define DISPI_INDEX_VRAM_64K    0xA

#define DISPI_ID_MIN        0xB0C0
#define DISPI_ID_MAX        0xB0C6

#define DISPI_DISABLED      0x00
#define DISPI_ENABLED       0x01
#define DISPI_GETCAPS       0x02
#define DISPI_LFB_ENABLED   0x40
#define DISPI_NOCLEARMEM    0x80

static uint16_t dispi_read(uint16_t index) {
    outw(DISPI_IOPORT_INDEX, index);
    return inw(DISPI_IOPORT_DATA);
}

static void dispi_write(uint16_t index, uint16_t value) {
    outw(DISPI_IOPORT_INDEX, index);
    outw(DISPI_IOPORT_DATA, value);
}

/* VirtualBox extensions of the same interface */
#define DISPI_INDEX_VBOX_CFG     0xC
#define DISPI_CFG_VRAM_SIZE      0x0001
#define DISPI_ID_VBOX_MIN        0xBE00
#define DISPI_ID_VBOX_MAX        0xBE04

static int id_known(uint16_t id) {
    return (id >= DISPI_ID_MIN && id <= DISPI_ID_MAX) ||
           (id >= DISPI_ID_VBOX_MIN && id <= DISPI_ID_VBOX_MAX);
}

/*
 * The ID register holds whatever version the last driver wrote into it
 * (VirtualBox keeps its own IDs there after its BIOS ran), so asking for
 * a version and reading it back is the reliable test.
 */
static int dispi_present(void) {
    if (id_known(dispi_read(DISPI_INDEX_ID))) return 1;
    static const uint16_t versions[] = { 0xB0C5, 0xB0C4, 0xB0C2, 0xB0C0 };
    for (unsigned i = 0; i < sizeof(versions) / sizeof(versions[0]); i++) {
        dispi_write(DISPI_INDEX_ID, versions[i]);
        if (dispi_read(DISPI_INDEX_ID) == versions[i]) return 1;
    }
    return 0;
}

/*
 * Video memory in bytes, 0 when unknown. Bochs and QEMU report it in 64 KiB
 * units at index 0xA; VirtualBox uses that index for something else (it
 * answers 1) and reports the size through its configuration register.
 */
static uint32_t dispi_video_memory(void) {
    uint32_t vram = (uint32_t)dispi_read(DISPI_INDEX_VRAM_64K) * 64u * 1024u;
    if (vram >= 1024u * 1024u) return vram;
    outw(DISPI_IOPORT_INDEX, DISPI_INDEX_VBOX_CFG);
    outw(DISPI_IOPORT_DATA, DISPI_CFG_VRAM_SIZE);
    uint32_t size = inl(DISPI_IOPORT_DATA);
    if (size >= 1024u * 1024u && size <= 1024u * 1024u * 1024u) return size;
    return 0;
}

/* Strong overrides of the weak hooks in kernel/drivers/framebuffer.c */

int fb_hw_flip_setup(uint64_t phys_addr, int w, int h, int bpp,
                     uint32_t* pitch_io) {
    (void)phys_addr;
    if (bpp != 32 || w <= 0 || h <= 0 || h * 2 > 0xFFFF) return 0;

    if (!dispi_present()) return 0;

    /* Enough VRAM for two full pages? (unknown: try, the read-back below
     * tells whether the controller took it) */
    uint32_t vram = dispi_video_memory();
    uint32_t page = (uint32_t)w * 4u * (uint32_t)h;
    if (vram && vram < page * 2u) return 0;

    /* Re-set the current mode with a doubled virtual height. NOCLEARMEM
     * keeps VRAM intact; the first flush repaints everything anyway. */
    dispi_write(DISPI_INDEX_ENABLE,      DISPI_DISABLED);
    dispi_write(DISPI_INDEX_XRES,        (uint16_t)w);
    dispi_write(DISPI_INDEX_YRES,        (uint16_t)h);
    dispi_write(DISPI_INDEX_BPP,         32);
    dispi_write(DISPI_INDEX_VIRT_WIDTH,  (uint16_t)w);
    dispi_write(DISPI_INDEX_VIRT_HEIGHT, (uint16_t)(h * 2));
    dispi_write(DISPI_INDEX_X_OFFSET,    0);
    dispi_write(DISPI_INDEX_Y_OFFSET,    0);
    dispi_write(DISPI_INDEX_ENABLE,
                DISPI_ENABLED | DISPI_LFB_ENABLED | DISPI_NOCLEARMEM);

    /* Confirm the controller accepted the doubled virtual height */
    if (dispi_read(DISPI_INDEX_VIRT_HEIGHT) < (uint16_t)(h * 2)) {
        dispi_write(DISPI_INDEX_VIRT_HEIGHT, (uint16_t)h);
        return 0;
    }

    *pitch_io = (uint32_t)w * 4u;   /* linear: pitch == width * bytes/px */
    return 2;
}

void fb_hw_flip(int y_offset) {
    dispi_write(DISPI_INDEX_Y_OFFSET, (uint16_t)y_offset);
}

/* Sizes tried, best first, when no size was asked for */
static const uint16_t g_sizes[][2] = {
    { 1920, 1080 }, { 1680, 1050 }, { 1600, 900 }, { 1440, 900 },
    { 1368, 768 }, { 1280, 800 }, { 1280, 720 }, { 1024, 768 }, { 800, 600 },
};

int fb_hw_set_mode(uint32_t want_w, uint32_t want_h, uint32_t* w, uint32_t* h,
                   uint32_t* pitch, uint8_t* bpp) {
    if (!dispi_present()) return 0;
    uint16_t id = dispi_read(DISPI_INDEX_ID);

    uint32_t vram = dispi_video_memory();
    /* The largest mode the controller supports */
    uint16_t enable = dispi_read(DISPI_INDEX_ENABLE);
    dispi_write(DISPI_INDEX_ENABLE, (uint16_t)(enable | DISPI_GETCAPS));
    uint32_t max_w = dispi_read(DISPI_INDEX_XRES);
    uint32_t max_h = dispi_read(DISPI_INDEX_YRES);
    dispi_write(DISPI_INDEX_ENABLE, enable);
    if (max_w < 640 || max_h < 480) { max_w = 1920; max_h = 1080; }

    debug_log("display: controller ");
    debug_log_hex(id);
    debug_log(", video memory ");
    debug_log_decimal(vram / (1024 * 1024));
    debug_log(" MiB, firmware mode ");
    debug_log_decimal(*w); debug_log("x"); debug_log_decimal(*h);
    debug_log("x"); debug_log_decimal(*bpp); debug_log("\n");

    uint32_t nw = 0, nh = 0;
    if (want_w) {
        /* Asked for: use it if it fits, as a width the controller likes */
        want_w &= ~7u;
        if (want_w <= max_w && want_h <= max_h && (!vram || want_w * want_h * 4u <= vram)) {
            nw = want_w; nh = want_h;
        }
    }
    if (!nw) {
        for (unsigned i = 0; i < sizeof(g_sizes) / sizeof(g_sizes[0]); i++) {
            uint32_t cw = g_sizes[i][0], ch = g_sizes[i][1];
            if (cw > max_w || ch > max_h) continue;
            if (vram && cw * ch * 4u > vram) continue;
            nw = cw; nh = ch;
            break;
        }
        /* Never smaller than what the firmware already gave us, unless
         * that mode is not 32-bit colour */
        if (*bpp == 32 && nw * nh <= *w * *h) nw = 0;
    }
    if (!nw || (nw == *w && nh == *h && *bpp == 32)) {
        if (vram && vram < 1920u * 1080u * 4u && !want_w) {
            debug_log("display: more video memory allows a larger screen "
                      "(16 MiB for 1920x1080)\n");
        }
        return 0;
    }

    dispi_write(DISPI_INDEX_ENABLE,      DISPI_DISABLED);
    dispi_write(DISPI_INDEX_XRES,        (uint16_t)nw);
    dispi_write(DISPI_INDEX_YRES,        (uint16_t)nh);
    dispi_write(DISPI_INDEX_BPP,         32);
    dispi_write(DISPI_INDEX_VIRT_WIDTH,  (uint16_t)nw);
    dispi_write(DISPI_INDEX_VIRT_HEIGHT, (uint16_t)nh);
    dispi_write(DISPI_INDEX_X_OFFSET,    0);
    dispi_write(DISPI_INDEX_Y_OFFSET,    0);
    dispi_write(DISPI_INDEX_ENABLE,      DISPI_ENABLED | DISPI_LFB_ENABLED);

    if (dispi_read(DISPI_INDEX_XRES) != nw || dispi_read(DISPI_INDEX_YRES) != nh ||
        dispi_read(DISPI_INDEX_BPP) != 32) {
        /* Not accepted: put the firmware's mode back */
        dispi_write(DISPI_INDEX_ENABLE,      DISPI_DISABLED);
        dispi_write(DISPI_INDEX_XRES,        (uint16_t)*w);
        dispi_write(DISPI_INDEX_YRES,        (uint16_t)*h);
        dispi_write(DISPI_INDEX_BPP,         *bpp);
        dispi_write(DISPI_INDEX_VIRT_WIDTH,  (uint16_t)(*pitch / (*bpp / 8u)));
        dispi_write(DISPI_INDEX_VIRT_HEIGHT, (uint16_t)*h);
        dispi_write(DISPI_INDEX_ENABLE,      DISPI_ENABLED | DISPI_LFB_ENABLED);
        debug_log("display: mode change refused\n");
        return 0;
    }
    debug_log("display: switched to ");
    debug_log_decimal(nw); debug_log("x"); debug_log_decimal(nh); debug_log("\n");
    *w = nw; *h = nh; *pitch = nw * 4u; *bpp = 32;
    return 1;
}

static uint32_t g_max_w = 0, g_max_h = 0, g_vram = 0;

static void read_limits(void) {
    if (g_max_w) return;
    if (!dispi_present()) return;
    g_vram = dispi_video_memory();
    uint16_t enable = dispi_read(DISPI_INDEX_ENABLE);
    dispi_write(DISPI_INDEX_ENABLE, (uint16_t)(enable | DISPI_GETCAPS));
    g_max_w = dispi_read(DISPI_INDEX_XRES);
    g_max_h = dispi_read(DISPI_INDEX_YRES);
    dispi_write(DISPI_INDEX_ENABLE, enable);
    if (g_max_w < 640 || g_max_h < 480) { g_max_w = 1920; g_max_h = 1080; }
}

uint32_t fb_hw_video_memory(void) {
    read_limits();
    return g_vram;
}

int fb_hw_list_modes(uint16_t (*out)[2], int max) {
    read_limits();
    if (!g_max_w) return 0;
    int n = 0;
    for (unsigned i = 0; i < sizeof(g_sizes) / sizeof(g_sizes[0]) && n < max; i++) {
        uint32_t w = g_sizes[i][0], h = g_sizes[i][1];
        if (w > g_max_w || h > g_max_h || (g_vram && w * h * 4u > g_vram)) continue;
        out[n][0] = (uint16_t)w;
        out[n][1] = (uint16_t)h;
        n++;
    }
    return n;
}
