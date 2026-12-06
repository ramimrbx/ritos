# The RBX executable format

`.rbx` is the only executable format RitOS runs, the way `.exe` is on
Windows. The SDK produces it; you rarely need these details, but they are
fixed and documented so other tools can produce RBX files too.

## Layout

```
offset 0    rbx_header_t (64 bytes)
offset 64   program image (code_size bytes), loaded at load_addr
            [icon: 64x64 ARGB, 16384 bytes, at icon_offset]   optional
```

```c
typedef struct rbx_header {
    char     magic[4];      /* "RBX2" */
    uint16_t version;       /* 2 */
    uint16_t arch;          /* 1 = x86 (32-bit) */
    uint16_t type;          /* 2 = program, 1 = module (desktop parts) */
    uint16_t header_size;   /* 64 */
    uint32_t flags;         /* 0 */
    uint32_t load_addr;     /* where the image goes, 0x40000040 for programs */
    uint32_t entry_point;   /* absolute address of ritos_entry */
    uint32_t code_size;     /* bytes of image after the header */
    uint32_t bss_size;      /* zeroed bytes after the image */
    uint32_t checksum;      /* byte sum of the image */
    uint32_t icon_offset;   /* file offset of the icon, 0 if none */
    uint32_t icon_size;     /* 16384 or 0 */
    char     name[20];      /* display name, NUL-terminated */
} rbx_header_t;             /* little-endian, packed */
```

Defined in `sdk/include/rbx_format.h`, shared by the loader and the tools.

## Loading

The loader refuses a file whose magic, version, architecture, type, header
size or checksum is wrong, or whose image does not fit in the program area
(`0x40000000`–`0x80000000`). It then creates a new address space, copies the
image to `load_addr`, zeroes `bss_size` bytes, maps the first 64 KB of the
stack (below `0xBFF00000`; it grows on demand up to 1 MB), and starts the
program at `entry_point` in user mode. The program heap starts at
`0x80000000` and grows when the runtime asks for more.

A program's address space:

```
0x40000000 - 0x7FFFFFFF  program image
0x80000000 - 0xAFFFFFFF  heap
0xBFE00000 - 0xBFEFFFFF  stack
everything else          not accessible (kernel, devices, other programs)
```

## Icons

The icon is 64×64 pixels, 32-bit `0xAARRGGBB`, little-endian, row by row.
`sdk/tools/png_to_icon.py` converts a picture; the SDK Makefile embeds
`icon.png` automatically. The start menu, taskbar, title bar and File
Manager read the icon straight from the `.rbx`.

## Building an RBX by hand

```sh
gcc -m32 -ffreestanding -fno-pie -fno-pic -fno-stack-protector -nostdlib \
    -Isdk/include -c main.c -o main.o
gcc -m32 -c sdk/runtime/crt0.s -o crt0.o
gcc -m32 -ffreestanding -fno-pie -nostdlib -Isdk/include -c sdk/runtime/runtime.c -o runtime.o
gcc -m32 -ffreestanding -fno-pie -nostdlib -Isdk/include -c sdk/runtime/libc.c -o libc.o
ld -m elf_i386 -nostdlib -e ritos_entry -Ttext 0x40000040 -o app.elf \
   main.o crt0.o runtime.o libc.o $(gcc -m32 -print-libgcc-file-name)
g++ -O2 -Isdk/include sdk/tools/elf_to_rbx.cpp -o elf_to_rbx
./elf_to_rbx --type=program --name="My App" --icon=icon.argb app.elf app.rbx
```

## System calls (for other languages)

A program enters the kernel with `int 0x80`: `EAX` = call number, `EBX` =
address of the arguments (eight 32-bit words, normally the caller's stack
arguments); the result comes back in `EAX`. Call numbers below `0x100` are
positions in `struct RitOS_API` (`version` is 0, `print` is 1, …). Calls
from `0x100` are for the runtime: `0x100` exit(code), `0x101`
heap_end(new_end) → actual end, `0x102` yield. The runtime's stub table in
`sdk/runtime/crt0.s` is the reference implementation.
