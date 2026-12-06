# RitOS - Modern C++ Operating System

RitOS is a custom x86 32-bit freestanding operating system with its own kernel and a C++ graphical desktop drawn on a linear framebuffer (up to 1920x1080, 32-bit colour, antialiased Instrument Sans text). VGA text mode (80x25) remains only as a fallback when no framebuffer is available.

The kernel runs interrupt-driven, with paging and preemptive multitasking. The desktop and every app are standalone `.rbx` programs, each in its own user-mode process (ring 3) with its own window; a kernel compositor puts the windows on screen. A crashing app closes only its own window, and a crashing desktop is restarted while the apps keep running. It features a Virtual File System, File Explorer with CRUD actions, a Text Editor, a Calculator, Clock, Calendar, System Monitor, Terminal and Image Viewer.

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
                     thread switching, system gate stubs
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
  runtime/        app startup glue: application_shim, runtime_support,
                  system_startup
  libraries/
    rit/            core userland library: string, object, virtual
                    filesystem, system (<rit/...>)
    graphical_interface/  window/desktop toolkit (<ritos/...>)
    compositor/     experimental compositor stack (not yet built)
  shell/          components that ARE the desktop: desktop, taskbar,
                  start_menu, status_bars
  applications/   ordinary launchable apps: calculator, terminal,
                  text_editor, file_manager, system_monitor, ...
assets/         Graphics and fonts
  sources/        real sources (svg)
  generated/      headers and icon blobs generated from them
tools/          Host-side build tools: embed_filesystem, elf_to_rbx,
                generators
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
is defined once in `userspace/libraries/rit/include/rit/rbx_format.h`, shared by the
in-OS loader and the build tools, and the loader validates every field before
executing anything — corrupt, truncated, or wrong-architecture binaries are
refused.

`.rbx` files can be run from anywhere in the OS:

*   **File Explorer** — select an `.rbx` file and press *Open* (or Enter).
*   **Terminal** — `run <name>` or `run /system/executables/<name>.rbx`.
*   **Desktop / Start Menu** — icons launch the corresponding `.rbx`.

At build time, `tools/elf_to_rbx.cpp` packages the linker's intermediate ELF
output into RBX; the OS itself never sees or understands ELF.

Each `.rbx` also carries its own 32×32 icon (embedded by the build from
`assets/sources/icons/*.svg`), so launchers read an app's icon from the
executable itself — nothing is hardcoded in the desktop.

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
/users/<user>/   the user's world: desktop/ and launcher/ shortcuts,
                 documents/, configuration/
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
  kernel. Programs may read it but never write it, and page 0 is not
  accessible to programs at all. Each process gets its own user half:

```
0x40000000  program images (.rbx load addresses)
0x80000000  process heap, grown on demand
0xA0000000  window surfaces (16 MiB slot per window)
0xBFE00000  stack (1 MiB)
0xBFF00000  per-process runtime page
```

### Processes and scheduling
Threads are scheduled round robin with a 10 ms time slice; the timer preempts
user code and the idle loop, kernel code runs to completion. A process is an
address space plus its threads. The desktop runs as process 1: a kernel
supervisor thread starts it and starts it again if it ever crashes. Programs
sleep until an event arrives, and the CPU halts when nothing is ready to
run.

### The system gate
Programs still use the familiar `RitOS_API` table. Inside a process that
table is the *gate table*: each slot is a small stub that traps into the
kernel (`int 0x80`) with its slot number. The kernel checks every pointer it
is asked to write through before calling the real function, and memory
allocation and the launch handler are served inside the process itself.
API version 2 adds `uptime_ms`, `sleep_ms`, `wait_for_input`,
`memory_total`, `memory_free`, `cpu_load_permille` and `process_count`; new
entries are only ever appended, so older programs keep working.

### Windows and the compositor
Every program draws into its own window *surface*, a block of pixels mapped
into its address space. Drawing calls (`fb_fill_rect`, `fb_draw_text`, ...)
go to the surface chosen with `window_begin_paint`; programs never touch the
screen. The compositor (a kernel thread) stacks the surfaces in layers -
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
* **Apps** (`/system/executables/*.rbx`) - Calculator, Calendar, Clock,
  File Manager, Image Viewer, Settings, System Monitor, Terminal, Text
  Editor. Each app is written as a window module and linked with
  `userspace/runtime/application_host.cpp`, which makes it a standalone
  program: it opens the window, runs the event loop and handles the title
  bar (drag, double-click to maximize, minimize, maximize, close).
  Starting an app that is already open brings its window to the front.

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
qemu-system-i386 -cdrom build/ritos-v0.7.0.iso -boot d \
    -drive file=disk.img,format=raw,if=ide
```

---

## 🚀 How to Run the Project

You can run the bootable ISO using the QEMU emulator:

```bash
qemu-system-i386 -cdrom build/ritos-v0.7.0.iso -m 256 -serial stdio
```

or simply `make run`.

### Emulation Controls & Keyboard Shortcuts

Once the system boots, you will see a GRUB bootloader menu. Press **Enter** to boot RitOS. After the boot sequence loads, the C++ GUI desktop will launch:

*   **Mouse Interaction**: Click a desktop icon to start an application. Drag a title bar to move its window, double-click it to maximize. The title bar buttons minimize, maximize/restore and close. Taskbar buttons bring a window to the front or minimize it.
*   **Switching Windows**: The Tab key brings the next window to the front.
*   **Start Menu**: Click `☼ Start` in the bottom-left corner of the taskbar to toggle the popup Start Menu. Click `Shut Down` inside the menu to exit.
