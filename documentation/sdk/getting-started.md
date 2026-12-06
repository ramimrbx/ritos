# Getting started with RitOS programs

This guide explains how a RitOS program works, from `main` to the `.rbx`
file, so that you can write one with nothing but the SDK and these pages.

## How a program runs

RitOS works like the operating systems you already know:

* **Every program has its own memory.** It sees its code, its data, its heap
  and its stack, and nothing else. The kernel, the screen, the devices and
  every other program are out of reach; touching them stops the program with
  an error window, and the rest of the system keeps running.
* **Everything goes through the system.** Windows, buttons, text, files, the
  clock, other programs: a program asks the system for them through the
  RitOS API (`<ritos.h>`). Each API function is a system call; the kernel
  checks every pointer it is given before it reads or writes through it.
* **The system draws the windows.** A program describes its window ("a label
  here, a button there") and the RitOS UI toolkit draws it in the system
  style, handles the mouse and keyboard, and sends the program events such as
  "this button was clicked". Programs that need their own graphics draw into
  a *canvas* control, which still never gives them the screen.
* **An `.rbx` file is the whole program.** No installer and no shared
  libraries: the SDK runtime is linked into the file.

## The smallest program

```c
#include <ritos.h>

int main(void) {
    int win = ui_window("Hello", 360, 140, 0);       /* client area 360x140 */
    int ok  = ui_button(win, 24, 80, 120, 32, "Close");
    ui_label(win, 24, 24, 312, 24, "Hello from RitOS!");
    ui_style(win, ok, UI_STYLE_ACCENT);

    ritos_event e;
    while (ui_wait(&e, 0)) {                         /* sleep until something happens */
        if (e.type == RITOS_EVENT_CLOSE) break;      /* the close button */
        if (e.type == UI_EVENT_CLICK && e.x == ok) break;
    }
    return 0;                                        /* the window closes with the program */
}
```

What happens:

1. RitOS loads the `.rbx` into a new process and starts the SDK runtime,
   which sets up the API table and the heap and then calls `main`.
2. `ui_window` creates an application window with a title bar, the
   program's icon, minimize/maximize/close buttons and a taskbar button.
3. The controls are created inside the window's *client area* (below the
   title bar), in pixels from its top-left corner.
4. `ui_wait` puts the program to sleep until an event arrives. A waiting
   program uses no processor time.
5. Returning from `main` (or calling `rt_exit`) ends the program and closes
   its windows.

## Building

```sh
make -C sdk APP=path/to/folder [TITLE="Shown name"] [NAME=filename]
```

The SDK compiles every `.c` and `.cpp` file in the folder and writes
`folder/build/NAME.rbx` (NAME defaults to the folder name). An `icon.png` in
the folder becomes the program's icon: it appears on the title bar, the
taskbar, the start menu and in File Manager.

The compiler flags matter, and the SDK Makefile sets them: 32-bit code
(`-m32`), freestanding (`-ffreestanding -nostdlib`), no position-independent
code, no stack protector. Programs are linked at `0x40000040` and entered at
`ritos_entry` (the runtime).

### C++

`.cpp` files work too (`-fno-exceptions -fno-rtti`); `new` and `delete` use the
program's heap. Include `<ritos.h>` as usual; it is wrapped in `extern "C"`.

### What is available

There is no standard C library. `<ritos.h>` provides what programs need:
`malloc`/`calloc`/`realloc`/`free`, `memset`/`memcpy`/`memmove`/`memcmp`,
`strlen`/`strcmp`/`strncmp`/`strcpy`/`strncpy`/`strcat`/`strchr`/`strrchr`/
`strstr`/`strdup`, `rt_copy` (safe copy), `rt_atoi` and `rt_format`
(printf-style formatting into a buffer). Floating point (`float`, `double`)
works; 64-bit integer arithmetic works (the SDK links the compiler's helper
library).

## Installing

Any `.rbx` can be opened from File Manager or started from the Terminal
(`run /path/to/app.rbx`). Files in `/apps` are listed in the start menu
automatically, with their icon and the name given by `TITLE`.

Getting a file into RitOS:

* **From a disk.** Copy the `.rbx` onto a FAT16/FAT32 disk image, start RitOS
  with the disk attached (`qemu-system-i386 -cdrom ritos.iso -drive
  file=disk.img,format=raw,if=ide`), press *Import disk* in File Manager (or
  type `mount` in the Terminal). The file appears in `/volumes/disk`; open
  it, or move it to `/apps` with the Terminal: `mv /volumes/disk/APP.RBX
  /apps/app.rbx`.
* **In the system image.** Add an `EMBED_FILES` entry in the main Makefile
  (`/apps/myapp.rbx=path/to/myapp.rbx`), or list an SDK example in
  `SDK_EXAMPLES`.

## The event loop

Programs are event driven. `ui_wait(&e, timeout_ms)` returns the next event
from any of the program's windows (`e.window` tells which), or 0 after
`timeout_ms` milliseconds (0 = wait forever). Use a timeout for things that
change on their own, like a clock:

```c
for (;;) {
    int got = ui_wait(&e, 1000);       /* at least once a second */
    update_clock();
    if (!got) continue;
    if (e.type == RITOS_EVENT_CLOSE) break;
    ...
}
```

The most common events:

| Event | Meaning | Fields |
|---|---|---|
| `RITOS_EVENT_CLOSE` | the user pressed close | – |
| `UI_EVENT_CLICK` | a button (or picture tile) was pressed | `x` = control |
| `UI_EVENT_CHANGE` | text, a toggle or a list selection changed | `x` = control, `y` = new value (text: length) |
| `UI_EVENT_SUBMIT` | Enter in a text box, double-click/Enter on a list row | `x` = control, `y` = value |
| `RITOS_EVENT_KEY` | a key no control used | `key` |
| `RITOS_EVENT_RESIZE` | the window changed size | `x`, `y` = client size |
| `UI_EVENT_MENU` | a menu item was chosen | `x` = item id |
| `UI_EVENT_DIALOG` | a message box was answered | `x` = button, `y` = dialog id |

The full list is in the [API reference](api-reference.md#events).

If a program does not react to the close button, a second press after three
seconds ends it.

## Program arguments

A program can be started with an argument, usually a file to open:
`rt_open_with("Text Editor", "/users/ramim/documents/notes.txt")`. The
started program reads it with `rt_argument(buffer, size)` (empty if none).
File Manager starts `.txt` files in Text Editor and `.bmp`/`.rimg` pictures
in Image Viewer this way.

## Where things are

```
/apps/                      installed programs (start menu)
/system/executables/        the system applications
/system/shell/              the desktop
/users/<user>/documents/    the user's documents
/users/<user>/pictures/     pictures
/users/<user>/desktop/      desktop shortcuts (.stct)
/users/<user>/configuration/appearance.txt   wallpaper=N
/volumes/disk/              files imported from a disk
```

Paths are absolute. Folders are simply the parts of paths; a file name may
not contain `/`.

## Next

* [UI toolkit](ui-toolkit.md) – all controls and how to lay them out
* [API reference](api-reference.md) – every function
* `sdk/examples/sketch` – a canvas program with mouse drawing
* `userspace/applications/*/main.c` – the system applications are ordinary
  SDK programs; they are good, complete examples
