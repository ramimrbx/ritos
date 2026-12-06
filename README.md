# RitOS

RitOS is an operating system with its own kernel (x86, 32-bit today) and a
modern graphical desktop: a 1920x1080 compositor with shadows and
animations, Inter and JetBrains Mono text (and Bengali), vector wallpapers,
and a system UI toolkit that draws every application in the same style.

Programs are `.rbx` files. Each one runs in its own protected address space
(ring 3) and reaches windows, files, time and other programs **only through
the RitOS API**: it never sees kernel memory, the screen or the devices. A
crashing app closes only its own window; a crashing desktop is restarted
while the apps keep running.

Built in: Browser (the default web browser), File Manager, Text Editor,
Calculator, Clock (with stopwatch and timer), Calendar, System Monitor (with
End task), Settings (wallpapers, display, network, devices), Terminal and
Image Viewer — all ordinary SDK programs.

Hardware: wired networking (Intel PRO/1000) with a TCP/IP stack, USB 3
(xHCI) with keyboards, mice and flash drives, ATA disks, and Bochs/QEMU/
VirtualBox displays at any resolution.

**Writing apps:** see [`sdk/README.md`](sdk/README.md) and
[`documentation/sdk/`](documentation/sdk/getting-started.md). Build with the
SDK, copy the `.rbx` into RitOS, run it — the OS needs no changes.

---

## 📋 Prerequisites

To build and run RitOS, you need an x86/x86_64 Linux host system (such as Ubuntu or Debian) with the following packages installed:

1. **Build Tools**: `gcc` and `g++` with 32-bit multilib support (since RitOS runs in 32-bit Protected Mode).
2. **ISO Creation Utilities**: `grub-mkrescue` and `xorriso` (used to package the OS binary into a bootable ISO).
3. **Emulator**: `qemu-system-x86` (to run the compiled ISO).

### Installing Dependencies (Ubuntu/Debian)

You can automatically install or update all required packages using the build tool:
```bash
./hive toolsync
```

Alternatively, you can manually run:
```bash
sudo apt update && sudo apt install -y \
    build-essential \
    gcc-multilib \
    g++-multilib \
    grub-pc-bin \
    xorriso \
    mtools \
    qemu-system-x86
```


---

## 🛠️ How to Build the Project

RitOS can be built using either the provided shell script or GNU Make.

### Method 1: Using the Build Script (Recommended)

The build script automatically cleans old binaries, sets up any paths for tools, and compiles the bootable ISO:
```bash
./hive build -iso
```

### Method 2: Using GNU Make Directly

If you prefer to run the compilation steps manually:
```bash
# Clean previous build artifacts
make clean

# Compile the kernel, userspace, and applications, and generate ritos.iso
make
```

Upon successful compilation, two main targets will be generated under `build/`:
*   `build/ritos.bin`: The raw kernel ELF binary.
*   `build/ritos-v<version>.iso`: The bootable ISO image containing the GRUB bootloader configuration and the kernel binary.

---

## 📁 Source Layout

The tree separates portable code from machine-specific code, then organizes
the portable side by privilege layer. RitOS targets many machines (x86 today;
x64, ARM, embedded/IoT devices planned), so everything CPU- or board-specific
lives in a port under `architecture/` and the rest of the tree never changes between
targets.

```
architecture/   One subdirectory per CPU/platform port (see architecture/README.md)
  x86/            the i386 BIOS/GRUB port (the only one implemented today)
    architecture.mk  toolchain, target flags, image packaging for this port
    boot/            multiboot entry (boot.s), GRUB config, linker script
    cpu/             GDT/TSS/IDT, interrupt entry, PIC + PIT, paging,
                     thread switching
    drivers/         PS/2 keyboard & mouse (interrupt driven), serial log,
                     VGA terminal, power, ATA disk, Bochs display
    include/         architecture-provided <kernel/...> headers (input_output.h,
                     x86_cpu.h)
kernel/         The portable kernel
  core/           kernel entry, kernel heap, page-frame allocator, scheduler
                  and processes, system calls
  drivers/        hardware-independent drivers (framebuffer renderer,
                  FAT filesystem driver over the storage interface)
  library/        freestanding helpers (string)
  include/        public kernel headers - the interfaces each port implements
userspace/      Everything that runs above the kernel (fully portable)
  interface/      the kernel<->user API surface (<ritos/interface.hpp>)
  runtime/        system_startup (starts the desktop), runtime_support,
                  application_shim (for the desktop's C++ modules)
  libraries/
    rit/            core userland library: string, object, virtual
                    filesystem, system (<rit/...>)
    graphical_interface/  window/desktop toolkit (<ritos/...>)
    compositor/     experimental compositor stack (not yet built)
  shell/          components that ARE the desktop: desktop, taskbar,
                  start_menu, status_bars
  applications/   the system apps (SDK programs, one main.c each):
                  calculator, terminal, text_editor, file_manager, ...
sdk/            The RitOS SDK: <ritos.h>, the program runtime, the .rbx
                packer, examples, build system for your own apps
assets/         Graphics and fonts
  sources/        real sources (svg)
  generated/      headers and icon blobs generated from them
tools/          Host-side build tools: embed_filesystem and asset
                generators (fonts, icons, wallpapers, pictures)
hive            Build orchestration tool (hive build -iso, hive toolsync)
documentation/  Project documentation
build/          All build output (gitignored)
```

Builds select a port with `make ARCH=x86` (the default).

---

## 📦 RBX — the native executable format

`.rbx` is RitOS's own executable format — the equivalent of Windows' `.exe`.
Every program the OS runs (the desktop shell itself included) is an `.rbx`
file: a self-describing 64-byte header (magic `RBX2`, format version, target
CPU architecture, entry type, load address, entry point, code/bss sizes, a
checksum, and the program name) followed by the raw program image. The format
is defined once in `sdk/include/rbx_format.h`, shared by the
in-OS loader and the build tools, and the loader validates every field before
executing anything — corrupt, truncated, or wrong-architecture binaries are
refused.

`.rbx` files can be run from anywhere in the OS:

*   **File Explorer** — select an `.rbx` file and press *Open* (or Enter).
*   **Terminal** — `run <name>` or `run /system/executables/<name>.rbx`.
*   **Desktop / Start Menu** — icons launch the corresponding `.rbx`.

At build time, `sdk/tools/elf_to_rbx.cpp` packages the linker's intermediate ELF
output into RBX; the OS itself never sees or understands ELF.

Each `.rbx` also carries its own 64×64 icon (embedded by the build from
`assets/sources/icons/*.svg`, or `icon.png` in an SDK app), so launchers read
an app's icon from the executable itself — nothing is hardcoded in the
desktop. Programs placed in `/apps` appear in the start menu on their own.
The full format is documented in
[`documentation/sdk/rbx-format.md`](documentation/sdk/rbx-format.md).

### Shortcuts (`.stct`)

Desktop icons and start-menu entries are **shortcut files**, not hardcoded
lists. A `.stct` file's content is simply the path of the target executable
(e.g. `/system/executables/clock.rbx`). The desktop shows every shortcut in
the current user's `/users/<user>/desktop` folder; the start menu shows
everything in `/users/<user>/launcher`. The displayed name is
the shortcut's filename with the extension hidden, and the icon is read from
the target `.rbx`. In the File Explorer, shortcuts appear with their full
`.stct` name, and opening one launches its target.

---

## 🗂️ The OS filesystem

RitOS organizes its own filesystem by who owns the data and when it changes:

```
/system/         the OS itself: shell components and executables (.rbx),
                 manifest.txt
/apps/           installed programs (listed in the start menu)
/users/<user>/   the user's world: desktop/ and launcher/ shortcuts,
                 documents/, pictures/, configuration/
/volumes/        mounted real storage (see below)
/temporary/      scratch space
```

The account name is set at build time (default `ramim`) and every per-user
path is derived from it in `userspace/libraries/rit/include/rit/user_profile.h`:

```bash
make USER_NAME=rahim
```

---

## ⚙️ Kernel

### Interrupts and time
The x86 port installs its own GDT (with a TSS for ring changes), an IDT with
handlers for all CPU exceptions, remaps the 8259 PIC to vectors 32-47 and runs
the PIT at 1000 Hz. Keyboard (IRQ 1) and mouse (IRQ 12) are read the moment
data arrives and queued, so no key press or click is lost while a program is
busy. The keyboard understands Shift and Caps Lock. Kernel faults show a crash
screen with the register state instead of silently freezing; kernel
diagnostics go to the serial port (`make run` prints them to the terminal).

### Memory
* **Kernel heap** - right after the kernel image, sized at boot from the RAM
  the bootloader reports (16-64 MiB).
* **Page-frame allocator** - every other usable 4 KiB frame from the
  bootloader's memory map (multiboot 1 and 2).
* **Paging** - the first 1 GiB of physical memory is mapped 1:1 for the
  kernel, supervisor-only: programs can neither read nor write it. Window
  surfaces and device memory are kernel-only too. Each process gets its own
  user half:

```
0x40000000  program images (.rbx load addresses)
0x80000000  process heap (up to 768 MiB), grown on demand
0xBFE00000  stack (1 MiB, grows on demand)
```

### Processes and scheduling
Threads are scheduled round robin with a 10 ms time slice; the timer preempts
user code and the idle loop, kernel code runs to completion. A process is an
address space plus its threads. The desktop runs as process 1: a kernel
supervisor thread starts it and starts it again if it ever crashes. Programs
sleep until an event arrives, and the CPU halts when nothing is ready to
run.

### The system gate
Programs reach the kernel only with `int 0x80`. Every program carries the
SDK runtime (`sdk/runtime`), which builds the program's `RitOS_API` table:
each slot is a 16-byte stub that traps into the kernel with its slot number
and a pointer to its arguments. The kernel checks every pointer it is given
– memory it writes into must be writable program memory, memory it reads
must belong to the program – so no call can reach kernel memory or another
program. File contents are copied into the program (`vfs_read`), never
handed out as kernel pointers, and the heap (`malloc`) lives in the
program. New API entries are only ever appended, so older programs keep
working. Version 4 adds the UI toolkit, copied file access, process
management, wallpapers and program arguments.

### The UI toolkit
Like `win32k` on Windows, the window system includes a toolkit: a program
asks for a window and controls (labels, buttons, text boxes and areas,
lists with icons, progress bars, toggles, pictures, canvases, cards,
menus, message boxes) and the kernel draws them, follows the mouse and the
keyboard, blinks the cursor, scrolls, lays controls out again when the
window is resized, and sends the program events such as "button clicked".
Title bars are drawn by the system for every application window. Programs
that need their own graphics draw into a canvas control.
See [`documentation/sdk/ui-toolkit.md`](documentation/sdk/ui-toolkit.md).

### Windows and the compositor
Every window has a *surface*, a block of pixels in kernel memory. The
toolkit paints application windows; the desktop shell sends drawing
requests (`fb_fill_rect`, `fb_draw_text`, ...) that the kernel carries out
on the surface chosen with `window_begin_paint`. No program touches a
surface or the screen. The compositor (a kernel thread) stacks the surfaces in layers -
background, applications, taskbar, menus - with soft shadows and
transparency, draws the pointer, and turns keyboard and mouse input into
events for the program under the pointer or in focus. Window dragging,
minimizing, maximizing and focus are handled by the system, so even a busy
program's window can still be moved or minimized.

Windows fade and slide when they open, close, minimize and come back.
Application windows can be resized by dragging their left, right or bottom
edge or a bottom corner (the pointer changes shape there); the outline
follows the pointer and the app gets the new size on release.

### Shell features
* **Right-click menus** - on the desktop (Terminal, File Manager, System
  Monitor, Personalize, Refresh), on taskbar buttons (Minimize/Restore,
  Close window), on the empty taskbar (Show desktop) and on every title bar
  (Restore, Minimize, Maximize, Close). Menus are a small reusable class,
  `ritos::ContextMenu` (`graphical_interface/context_menu.hpp`).
* **Tooltips** - resting the pointer on a taskbar button shows the window
  title; on the clock, the full date in English and Bengali.
* **Icons** - 64x64 app icons, drawn from `assets/sources/icons/*.svg` and
  embedded in each `.rbx`.

### Bengali text
`fb_draw_text` takes UTF-8 and draws Bengali with Noto Sans Bengali (SIL
Open Font License). Shaping is done at build time with HarfBuzz
(`tools/generate_bengali_font.py`): every consonant with every vowel sign,
hasanta, ya-phala, ra-phala, reph and the common conjuncts are prepared as
single pictures; at run time the longest prepared sequence is used, a
pre-base vowel sign after a conjunct is moved in front of it, and marks are
placed on the letter before them. Typing Bengali (an input method) is not
there yet.

API version 3 adds `window_create`, `window_info`, `window_begin_paint`,
`window_present`, `window_set_state`, `window_list`, `wait_event`, `spawn`
and `exit_program`.

### Programs
* **Desktop** (`/system/shell/desktop.rbx`) - wallpaper, desktop icons,
  taskbar and start menu. The taskbar and start menu are modules
  (`taskbar.rbx`, `start_menu.rbx`) the desktop loads into itself.
* **Apps** (`/system/executables/*.rbx`) - Browser, Calculator, Calendar, Clock,
  File Manager, Image Viewer, Settings, System Monitor, Terminal, Text
  Editor. Each is an ordinary SDK program (`userspace/applications/*/main.c`)
  built on the UI toolkit. Starting an app that is already open brings its
  window to the front; File Manager opens text files in Text Editor and
  pictures in Image Viewer by passing them as the program's argument.
* **Open and Save dialogs** (`/system/executables/file_dialog.rbx`) - the
  system file picker. Text Editor and Image Viewer ask for files through it;
  Save keeps writing to the same file, Save As asks again.
* **Recycle Bin** - deleting in File Manager moves files to
  `/users/ramim/.recycle/`, shown as Recycle Bin (desktop icon and the
  places list), where they can be restored, deleted permanently or emptied.
* **Examples** (`/apps`) - `hello` and `sketch` from `sdk/examples`.

---

## 🧩 Writing programs (SDK)

```sh
make -C sdk APP=examples/hello        # -> sdk/examples/hello/build/hello.rbx
make -C sdk APP=~/myapp TITLE="My App"
```

```c
#include <ritos.h>

int main(void) {
    int win = ui_window("Hello", 360, 140, 0);
    int ok = ui_button(win, 24, 80, 120, 32, "Close");
    ui_label(win, 24, 24, 312, 24, "Hello from RitOS!");
    ritos_event e;
    while (ui_wait(&e, 0))
        if (e.type == RITOS_EVENT_CLOSE || (e.type == UI_EVENT_CLICK && e.x == ok)) break;
    return 0;
}
```

* [Getting started](documentation/sdk/getting-started.md)
* [UI toolkit](documentation/sdk/ui-toolkit.md)
* [API reference](documentation/sdk/api-reference.md)
* [RBX format](documentation/sdk/rbx-format.md)

---

## 💽 Real storage support

RitOS detects and operates real disks. The x86 port ships an ATA PIO driver;
on top of it a portable filesystem layer identifies what is on the disk
(FAT12/16/32, ext2/3/4, NTFS, exFAT - whole-disk or MBR-partitioned) and can
read and write files on FAT16/FAT32 volumes. In the Terminal:

*   `disk` — show the detected drive, capacity, and filesystem.
*   `mount` — import the volume's files into `/volumes/disk`.
*   `save <file>` — write a file from RitOS out to the physical disk.

Attach a disk in QEMU with:
```bash
qemu-system-i386 -cdrom build/ritos-v0.8.0.iso -boot d \
    -drive file=disk.img,format=raw,if=ide
```

---

## 🌐 Networking

The kernel drives three Ethernet cards: **Intel PRO/1000 (e1000)** (QEMU's
default, VirtualBox's for most machine types, many real boards), **AMD
PCnet-FAST III** (VirtualBox's default for machine type *Other*) and
**Realtek RTL8139** (QEMU `rtl8139`, older PCs). It runs its own network
stack (`kernel/net/`): Ethernet, ARP, IPv4, ICMP, UDP, DHCP, DNS and TCP.
The address comes from DHCP at start-up. Programs open TCP connections
through the RitOS API (`rt_resolve`, `rt_connect`, `rt_send`, `rt_receive`,
`rt_close`).

*   **Browser** (`/system/executables/browser.rbx`) is the default web
    browser: desktop icon, start menu, and the program File Manager and the
    Terminal open `.html` files and `browse <address>` with. It loads pages
    over **HTTP and HTTPS** — TLS 1.2 through [BearSSL](third_party/bearssl),
    with the certificate chain checked against the trusted root
    certificates in `userspace/applications/browser/trust_anchors.c`
    (made from Mozilla's list by `tools/generate_trust_anchors.py`) — and
    from local files. It lays out HTML with the page's **style sheets**
    (`<style>`, linked sheets and `style=` attributes: colours, sizes,
    weight, alignment, hidden parts, rows of links), shows **pictures**
    (PNG, JPEG, GIF, BMP through [stb_image](third_party/stb)), and fills in
    and sends **forms** (text, check boxes, choices, buttons; GET and
    POST), with cookies for the session. Search goes to DuckDuckGo.
    Not there yet: **JavaScript**, so pages that are built entirely by
    scripts stay empty; CSS boxes (margins, backgrounds, grid columns);
    WebP/SVG pictures; TLS 1.3-only sites.
*   **Settings → Network** shows the card, the link and the address.
*   Terminal: `net`, `ping <host>`, `browse <address>`.
*   Wi-Fi is not supported yet (it needs per-chip drivers, firmware and
    WPA); virtual machines always show a wired card.

## 🔌 USB

`kernel/usb/` drives **xHCI** (USB 3) controllers, which run every USB
speed: keyboards and mice (boot keyboards; mice and tablets through their
HID report descriptors) and flash drives (bulk-only transport, SCSI). A
plugged-in flash drive with a FAT file system becomes the **Disk** in File
Manager and the Terminal. Devices can be plugged in and out while RitOS
runs; **Settings → Devices** (and `devices` in the Terminal) lists them.
Older UHCI/OHCI/EHCI controllers and USB hubs are not supported yet.

In QEMU:
```bash
qemu-system-i386 -cdrom build/ritos-v0.8.0.iso -boot d -m 256 \
    -device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0 -device usb-tablet,bus=xhci.0 \
    -drive if=none,id=stick,format=raw,file=stick.img -device usb-storage,bus=xhci.0,drive=stick
```

---

## 🚀 How to Run the Project

You can run the bootable ISO using the QEMU emulator:

```bash
qemu-system-i386 -cdrom build/ritos-v0.8.0.iso -m 256 -serial stdio
```

or simply `make run`.

### VirtualBox

Create a VM with type **Other**, version **Other/Unknown** (32-bit) and
attach the ISO as the optical drive. RitOS runs in 64 MB of RAM (the
default for that type), but give it 256 MB to keep many apps open. Then in
**Settings → Display**:

*   **Video Memory: 32 MB** (at least 16 MB). The screen size depends on it:
    RitOS picks the largest of 1920×1080, 1680×1050, 1600×900, 1440×900,
    1368×768, 1280×800, 1280×720 and 1024×768 that the video memory holds.
    With the 4 MB some VM types start with, the screen stays at 1280×800 or
    smaller.
*   **Graphics Controller: VMSVGA** (the default) or **VBoxVGA**. RitOS sets
    the screen size itself through the controller, so it is not limited to
    the few modes VirtualBox's BIOS offers, and **Settings → Display** lists
    every size the video memory holds.
*   **Network**: the default **NAT** works as is with any of the adapter
    types **PCnet-FAST III** (the default for type Other), **PCnet-PCI II** or
    **Intel PRO/1000** (MT Desktop, T Server, MT Server).
*   **USB**: choose **USB 3.0 (xHCI) Controller** under **Settings → USB**
    to use USB keyboards, mice and flash drives (pass a flash drive through
    with the plus button there).

To choose a size yourself, open **Screen size** in the boot menu (press an
arrow key while the menu counts down) and pick one; on real hardware that
entry asks the firmware for that size.

RitOS keeps time with the processor's time-stamp counter, so animations and
clocks run at the right speed even when a virtual machine delivers timer
interrupts late.

Keyboard: VirtualBox uses the **right Ctrl** key as its host key, so use the
left Ctrl for shortcuts such as Ctrl+S. The mouse wheel works with the
default **PS/2 Mouse** pointing device.

QEMU's default display (`-vga std`) works the same way.

### Emulation Controls & Keyboard Shortcuts

Once the system boots, you will see a GRUB bootloader menu. Press **Enter** to boot RitOS. After the boot sequence loads, the C++ GUI desktop will launch:

*   **Mouse Interaction**: Click a desktop icon to start an application. Drag a title bar to move its window, double-click it to maximize. The title bar buttons minimize, maximize/restore and close. Taskbar buttons bring a window to the front or minimize it.
*   **Keyboard**: the Windows key opens the start menu. Inside an app, Tab moves between controls; on the desktop, Tab brings the next window to the front. Text fields support Shift+arrows, Ctrl+A, Ctrl+C, Ctrl+X and Ctrl+V; Text Editor has Ctrl+N, Ctrl+O and Ctrl+S.
*   **Quick settings**: the sliders button next to the clock opens dark mode, display and personalization shortcuts.
*   **Display**: Settings → Display changes the screen resolution and the scale (100–200%) while running.
*   **Right-click**: on the desktop, a title bar, a taskbar button or a file in File Manager for a menu.
*   **Start Menu**: Click `☼ Start` in the bottom-left corner of the taskbar to toggle the popup Start Menu. Click `Shut Down` inside the menu to exit.

## License

RitOS is free software under the **GNU General Public License, version 2 only**
(`GPL-2.0-only`), the same license as the Linux kernel; see [LICENSE](LICENSE).
Every source file carries an `SPDX-License-Identifier: GPL-2.0-only` line.
As with Linux, programs that only use RitOS through the RitOS API and the SDK
are not covered by the GPL; the fonts keep their own license (OFL), and the
third-party libraries in `third_party/` keep theirs (BearSSL: MIT; stb_image:
public domain or MIT).
