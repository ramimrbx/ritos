# RitOS SDK

Everything needed to write programs for RitOS without touching the operating
system itself. A program is a few C (or C++) files; the SDK turns them into a
single `.rbx` file, and that file is all RitOS needs to run it.

```
sdk/
  include/
    ritos.h          the header programs include: windows, controls,
                     files, time, programs, drawing, memory, text
    ritos_api.h      the system interface table and all constants
    rbx_format.h     the executable format
  runtime/           linked into every program
    crt0.s           start-up code and the system call stubs
    runtime.c        builds the API table, the heap, compatibility services
    libc.c           memset/strlen/... and rt_format
    cxx.cpp          new/delete for C++ programs
  tools/
    elf_to_rbx.cpp   packs the linker output into an .rbx
    png_to_icon.py   turns a picture into a program icon
  examples/
    hello/           the smallest complete program
    sketch/          drawing with the mouse on a canvas
  Makefile           builds one program
```

## Five-minute start

```sh
make -C sdk APP=examples/hello
# -> sdk/examples/hello/build/hello.rbx
```

Make your own:

```sh
mkdir -p ~/myapp
cp sdk/examples/hello/main.c ~/myapp/
cp my-icon.png ~/myapp/icon.png          # optional, any size
make -C sdk APP=~/myapp TITLE="My App"
```

Then get `~/myapp/build/myapp.rbx` into RitOS:

* put it on a FAT disk, start RitOS with the disk attached, press
  **Import disk** in File Manager (or `mount` in the Terminal) and open the
  file; or
* add it to the image at build time: list it in `SDK_EXAMPLES` in the main
  `Makefile`, or add an `EMBED_FILES` line placing it in `/apps`.

Programs in `/apps` show up in the start menu by themselves.

Host requirements: `gcc`/`g++` with 32-bit support (`gcc-multilib`,
`g++-multilib`), GNU `ld`, `make`; Python 3 with Pillow only for icons.

## Documentation

* [Getting started](../documentation/sdk/getting-started.md) – how programs
  run, the event loop, building and installing
* [UI toolkit](../documentation/sdk/ui-toolkit.md) – windows, controls,
  layout, events, menus, dialogs, canvases
* [API reference](../documentation/sdk/api-reference.md) – every function in
  `<ritos.h>`, events, keys, structures
* [RBX format](../documentation/sdk/rbx-format.md) – the executable file
