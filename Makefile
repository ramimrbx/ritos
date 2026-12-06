# SPDX-License-Identifier: GPL-2.0-only
# RitOS top-level build. Portable layers (kernel core, userspace/) are
# compiled the same way for every port; everything CPU/board specific comes
# from architecture/$(ARCH)/architecture.mk (toolchain, flags, boot code,
# image packaging).
ARCH ?= x86

NOGUI ?= 0

# Account the desktop belongs to: home folder /users/$(USER_NAME)
USER_NAME ?= ramim

.DEFAULT_GOAL := all

# All build artifacts live under build/, mirroring the source tree layout:
# objects (kernel/drivers/framebuffer.c -> build/kernel/drivers/framebuffer.o)
# and app binaries (userspace/applications/clock/ ->
# build/userspace/applications/clock/clock.{elf,rbx}) alike, so two sources
# with the same name can never collide in the build tree.
BUILD = build
GEN   = $(BUILD)/generated
TOOLS = $(BUILD)/tools
BIN   = $(BUILD)/ritos.bin

include architecture/$(ARCH)/architecture.mk

# Include roots: architecture headers first so a port can provide/override
# <kernel/...> headers (e.g. input_output.h), then portable kernel headers,
# generated asset headers, then the userspace layers in dependency order.
INC_C   = -Iarchitecture/$(ARCH)/include -Ikernel/include -Iassets/generated -Isdk/include -Iuserspace/libraries/rit/include
INC_CXX = $(INC_C) -Iuserspace/interface/include -Iuserspace/libraries/rit/include -Iuserspace/libraries/graphical_interface/include

CFLAGS = $(TARGET_CFLAGS) -ffreestanding -O2 -Wall -Wextra -fno-pie -fno-pic -fno-stack-protector $(INC_C) -nostdlib -MMD -MP
CXXFLAGS = $(TARGET_CFLAGS) -ffreestanding -O2 -Wall -Wextra -fno-exceptions -fno-rtti -fno-pie -fno-pic -fno-stack-protector $(INC_CXX) -nostdlib -MMD -MP
ASFLAGS = $(TARGET_ASFLAGS)
LDFLAGS = -m $(TARGET_LDEMU) -T $(LINKER_SCRIPT) -nostdlib -no-pie
LDFLAGS_APP = -m $(TARGET_LDEMU) -nostdlib

CXXFLAGS += -DRITOS_USER_NAME=\"$(USER_NAME)\"
CFLAGS   += -DRITOS_USER_NAME=\"$(USER_NAME)\"

ifeq ($(NOGUI),1)
CXXFLAGS += -DNOGUI=1
endif

# App load addresses. Programs live in the user image area of their
# process (0x40000000 and up, see kernel/include/kernel/user_layout.h), one
# megabyte apart so the desktop and the modules it loads never overlap.
desktop_ADDR        = 0x40000040
taskbar_ADDR        = 0x40100040
start_menu_ADDR     = 0x40200040
status_bars_ADDR    = 0x40300040
console_shell_ADDR  = 0x40000040

# App Targets (shell components live in userspace/shell/, ordinary
# applications in userspace/applications/)
ifeq ($(NOGUI),1)
APPS = console_shell calculator text_editor file_manager calendar settings clock system_monitor terminal
else
APPS = desktop taskbar start_menu calculator text_editor file_manager calendar settings clock system_monitor terminal image_viewer file_dialog browser
endif

# Each app builds in its own mirrored directory.
SHELL_APPS = desktop taskbar start_menu
app_dir  = userspace/$(if $(filter $(1),$(SHELL_APPS)),shell,applications)/$(1)
APPS_RBX = $(foreach app,$(APPS),$(BUILD)/$(call app_dir,$(app))/$(app).rbx)

# Where each app installs inside the OS filesystem: shell components (and
# the console shell) under /system/shell, everything else under
# /system/executables.
app_vfs_dir = /system/$(if $(filter $(1),$(SHELL_APPS) console_shell),shell,executables)

# Shortcuts (.stct): tiny files whose content is the target executable path.
# Desktop icons come from /users/$(USER_NAME)/desktop, start-menu entries
# from /users/$(USER_NAME)/launcher. Underscores in names display as spaces.
DESKTOP_SHORTCUTS  = Browser=browser System_Monitor=system_monitor Calculator=calculator Text_Editor=text_editor File_Manager=file_manager Clock=clock Calendar=calendar Settings=settings Terminal=terminal
LAUNCHER_SHORTCUTS = $(DESKTOP_SHORTCUTS) Image_Viewer=image_viewer

stct_name = $(word 1,$(subst =, ,$(1)))
stct_app  = $(word 2,$(subst =, ,$(1)))
STCT_DIR  = $(BUILD)/shortcuts

# Everything embed_filesystem packs into the VFS image, as
# <vfs-path>=<built-file>
EMBED_FILES = $(foreach app,$(APPS),$(call app_vfs_dir,$(app))/$(app).rbx=$(BUILD)/$(call app_dir,$(app))/$(app).rbx) \
              $(foreach s,$(DESKTOP_SHORTCUTS),/users/$(USER_NAME)/desktop/$(call stct_name,$(s)).stct=$(STCT_DIR)/desktop/$(call stct_name,$(s)).stct) \
              $(foreach s,$(LAUNCHER_SHORTCUTS),/users/$(USER_NAME)/launcher/$(call stct_name,$(s)).stct=$(STCT_DIR)/launcher/$(call stct_name,$(s)).stct) \
              /users/$(USER_NAME)/desktop/Recycle_Bin.stct=$(STCT_DIR)/desktop/Recycle_Bin.stct \
              /system/icons/recycle_bin.argb=assets/generated/icons/recycle_bin.argb \
              /users/$(USER_NAME)/documents/Welcome.html=assets/sources/pages/welcome.html

# Example programs built with the SDK, installed in /apps (programs there
# show up in the start menu)
SDK_EXAMPLES = hello sketch
SDK_EXAMPLE_RBX = $(foreach e,$(SDK_EXAMPLES),sdk/examples/$(e)/build/$(e).rbx)
EMBED_FILES += $(foreach e,$(SDK_EXAMPLES),/apps/$(e).rbx=sdk/examples/$(e)/build/$(e).rbx)

sdk/examples/%.rbx: FORCE
	$(MAKE) -C sdk APP=examples/$(firstword $(subst /, ,$*))

FORCE:

# Sample pictures for the Pictures folder (from the wallpaper artwork)
PICTURES = Bloom Dusk Aurora
PICTURE_FILES = $(foreach p,$(PICTURES),$(GEN)/pictures/$(p).bmp)
EMBED_FILES += $(foreach p,$(PICTURES),/users/$(USER_NAME)/pictures/$(p).bmp=$(GEN)/pictures/$(p).bmp)

$(PICTURE_FILES) &: tools/generate_pictures.py $(wildcard assets/sources/wallpapers/*)
	python3 tools/generate_pictures.py

# Kernel files: portable core + the port's drivers
C_SOURCES = $(wildcard kernel/core/*.c kernel/drivers/*.c kernel/library/*.c kernel/net/*.c kernel/usb/*.c) \
            $(ARCH_C_SOURCES)
KERNEL_CPP_SOURCES = userspace/runtime/runtime_support.cpp \
                     userspace/runtime/system_startup.cpp \
                     userspace/libraries/rit/source/system.cpp \
                     userspace/libraries/rit/source/virtual_filesystem.cpp \
                     userspace/interface/source/interface.cpp

OBJ = $(ARCH_OBJS) \
      $(patsubst %.c,$(BUILD)/%.o,$(C_SOURCES)) \
      $(patsubst %.cpp,$(BUILD)/%.o,$(KERNEL_CPP_SOURCES)) \
      $(GEN)/embedded_apps.o \
      $(GEN)/wallpaper.o

# The SDK runtime every program carries (sdk/runtime): start-up code that
# builds the system call table, the program's heap and a small C library.
SDK_LIBC    = $(BUILD)/sdk/runtime/libc.o
SDK_START   = $(BUILD)/sdk/runtime/crt0.o $(BUILD)/sdk/runtime/runtime.o
# Compiler helpers (64-bit division and the like)
LIBGCC      = $(shell $(CC) -m32 -print-libgcc-file-name)
# Programs are entered through the runtime
PROGRAM_LD  = $(LD) $(LDFLAGS_APP) -e ritos_entry

# Objects shared by the apps
APP_SHIM   = $(BUILD)/userspace/runtime/application_shim.o $(SDK_LIBC)
GUI_WINDOW = $(BUILD)/userspace/libraries/graphical_interface/source/window.o

all: assets/generated/font_8x16.h assets/generated/icons_32.h assets/generated/system_font.h assets/generated/bengali_font.h assets/generated/ui_icons.h $(BIN) $(IMAGE)

assets/generated/font_8x16.h:
	python3 tools/generate_font.py

# System fonts (Inter, JetBrains Mono) baked to AA coverage atlases. The
# generated header is kept in the repository; it is rebuilt when missing
# (needs: pip install freetype-py).
assets/generated/system_font.h:
	python3 tools/generate_system_font.py

assets/generated/icons_32.h:
	python3 tools/generate_icons.py

# Icons the UI toolkit uses in lists (folders, files, ...), from SVG
assets/generated/ui_icons.h: tools/generate_ui_icons.py $(wildcard assets/sources/ui_icons/*.svg)
	python3 tools/generate_ui_icons.py

# Bengali glyph tables, shaped at build time with HarfBuzz. The generated
# header is kept in the repository; it is only rebuilt when missing
# (needs: pip install uharfbuzz freetype-py).
assets/generated/bengali_font.h:
	python3 tools/generate_bengali_font.py

$(BIN): $(OBJ) $(LINKER_SCRIPT)
	@mkdir -p $(@D)
	$(LD) $(LDFLAGS) -o $@ $(OBJ)

# ── Generic compile rules (mirror source path under build/) ───────────────
$(BUILD)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: %.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/%.o: %.s
	@mkdir -p $(@D)
	$(AS) $(ASFLAGS) $< -o $@

# ── Host tools ─────────────────────────────────────────────────────────────
$(TOOLS)/embed_filesystem: tools/embed_filesystem.cpp
	@mkdir -p $(@D)
	g++ -O2 $< -o $@

$(TOOLS)/elf_to_rbx: sdk/tools/elf_to_rbx.cpp sdk/include/rbx_format.h
	@mkdir -p $(@D)
	g++ -O2 -Isdk/include $< -o $@

# ── Shortcut files ─────────────────────────────────────────────────────────
$(STCT_DIR)/.stamp: Makefile
	@mkdir -p $(STCT_DIR)/desktop $(STCT_DIR)/launcher
	@$(foreach s,$(DESKTOP_SHORTCUTS),printf '%s' '/system/executables/$(call stct_app,$(s)).rbx' > $(STCT_DIR)/desktop/$(call stct_name,$(s)).stct;)
	@$(foreach s,$(LAUNCHER_SHORTCUTS),printf '%s' '/system/executables/$(call stct_app,$(s)).rbx' > $(STCT_DIR)/launcher/$(call stct_name,$(s)).stct;)
	@# A shortcut may name an argument and its own icon on further lines
	@printf '%s\narg=%s\nicon=%s\n' /system/executables/file_manager.rbx /users/$(USER_NAME)/.recycle/ /system/icons/recycle_bin.argb > $(STCT_DIR)/desktop/Recycle_Bin.stct
	@touch $@

# ── VFS embedding (generated source lives under build/generated) ──────────
$(GEN)/embedded_apps.cpp: $(APPS_RBX) $(SDK_EXAMPLE_RBX) $(PICTURE_FILES) $(STCT_DIR)/.stamp $(TOOLS)/embed_filesystem assets/generated/icons/recycle_bin.argb assets/sources/pages/welcome.html
	@mkdir -p $(@D)
	$(TOOLS)/embed_filesystem $@ $(EMBED_FILES)

$(GEN)/embedded_apps.o: $(GEN)/embedded_apps.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -c $< -o $@

# ── Wallpapers (vector art rendered to raw ARGB blobs in the kernel) ──────
$(GEN)/wallpaper.s: tools/generate_wallpaper.py $(wildcard assets/sources/wallpapers/*)
	python3 tools/generate_wallpaper.py

$(GEN)/wallpaper.o: $(GEN)/wallpaper.s
	$(AS) $(ASFLAGS) $< -o $@

# ── RBX packaging (next to the .elf in the app's build directory) ─────────
# Apps, the desktop and console_shell are standalone programs entered via
# _start; taskbar and start menu are modules the desktop loads into itself
# (see RBX_TYPE_* in rit/rbx_format.h).
$(BUILD)/userspace/shell/desktop/desktop.rbx:                   RBX_TYPE = program
$(BUILD)/userspace/applications/console_shell/console_shell.rbx: RBX_TYPE = program
# Every app is a standalone program
$(foreach app,calculator text_editor file_manager calendar settings clock system_monitor terminal image_viewer file_dialog browser,$(eval $(BUILD)/userspace/applications/$(app)/$(app).rbx: RBX_TYPE = program))

# Apps with an icon get it embedded in their .rbx (32x32 ARGB)
ICON_APPS = system_monitor calculator text_editor file_manager clock calendar settings terminal image_viewer file_dialog browser
define APP_ICON_template
$(BUILD)/$(call app_dir,$(1))/$(1).rbx: RBX_ICON = assets/generated/icons/$(1).argb
$(BUILD)/$(call app_dir,$(1))/$(1).rbx: assets/generated/icons/$(1).argb
endef
$(foreach app,$(ICON_APPS),$(eval $(call APP_ICON_template,$(app))))

assets/generated/icons/%.argb:
	python3 tools/generate_icons.py

$(BUILD)/%.rbx: $(BUILD)/%.elf $(TOOLS)/elf_to_rbx
	$(TOOLS)/elf_to_rbx --type=$(or $(RBX_TYPE),module) $(if $(RBX_ICON),--icon=$(RBX_ICON)) $< $@

# Every standalone program also gets the runtime's start-up code
PROGRAMS = desktop console_shell
$(foreach p,$(PROGRAMS),$(eval $(BUILD)/$(call app_dir,$(p))/$(p).elf: $(SDK_START)))

# ── ELF link rules for shell components (userspace/shell/) ────────────────
$(BUILD)/userspace/shell/desktop/desktop.elf: $(BUILD)/userspace/shell/desktop/main.o $(BUILD)/userspace/libraries/graphical_interface/source/context_menu.o $(GUI_WINDOW) $(APP_SHIM)
	@mkdir -p $(@D)
	$(PROGRAM_LD) -Ttext $(desktop_ADDR) -o $@ $^

$(BUILD)/userspace/shell/taskbar/taskbar.elf: $(BUILD)/userspace/shell/taskbar/main.o $(APP_SHIM)
	@mkdir -p $(@D)
	$(LD) $(LDFLAGS_APP) -Ttext $(taskbar_ADDR) -e rbx_module_init -o $@ $^

$(BUILD)/userspace/shell/start_menu/start_menu.elf: $(BUILD)/userspace/shell/start_menu/main.o $(APP_SHIM)
	@mkdir -p $(@D)
	$(LD) $(LDFLAGS_APP) -Ttext $(start_menu_ADDR) -e rbx_module_init -o $@ $^

# ── ELF link rules for applications (userspace/applications/) ─────────────
$(BUILD)/userspace/applications/console_shell/console_shell.elf: $(BUILD)/userspace/applications/console_shell/main.o $(APP_SHIM)
	@mkdir -p $(@D)
	$(PROGRAM_LD) -Ttext $(console_shell_ADDR) -o $@ $^

# System applications are ordinary SDK programs: C sources in their folder,
# linked with the SDK runtime only (see sdk/README.md)
SYSTEM_APPS = calculator text_editor file_manager calendar settings clock system_monitor terminal image_viewer file_dialog browser
define SYSTEM_APP_template
$(BUILD)/userspace/applications/$(1)/$(1).elf: $(patsubst %.c,$(BUILD)/%.o,$(wildcard userspace/applications/$(1)/*.c)) $(SDK_START) $(SDK_LIBC)
	@mkdir -p $$(@D)
	$(PROGRAM_LD) -Ttext 0x40000040 -o $$@ $$^ $(LIBGCC)
endef
$(foreach app,$(SYSTEM_APPS),$(eval $(call SYSTEM_APP_template,$(app))))

# BearSSL (third_party/bearssl, MIT license): TLS for the Browser's https
BEARSSL_SRC  = $(shell find third_party/bearssl/src -name '*.c')
BEARSSL_OBJ  = $(patsubst %.c,$(BUILD)/%.o,$(BEARSSL_SRC))
BEARSSL_LIB  = $(BUILD)/third_party/libbearssl.a
BEARSSL_CFLAGS = $(TARGET_CFLAGS) -ffreestanding -O2 -fno-pie -fno-pic -fno-stack-protector -nostdlib \
                 -Ithird_party/shim -Ithird_party/bearssl/inc -Ithird_party/bearssl/src \
                 -DBR_USE_URANDOM=0 -DBR_USE_GETENTROPY=0 -DBR_USE_UNIX_TIME=0 \
                 -DBR_USE_WIN32_TIME=0 -DBR_USE_WIN32_RAND=0 -w
$(BUILD)/third_party/bearssl/%.o: third_party/bearssl/%.c
	@mkdir -p $(@D)
	$(CC) $(BEARSSL_CFLAGS) -c $< -o $@
$(BEARSSL_LIB): $(BEARSSL_OBJ)
	@mkdir -p $(@D)
	rm -f $@
	$(AR) rcs $@ $^
$(BUILD)/userspace/applications/browser/browser.elf: $(BEARSSL_LIB)
$(BUILD)/userspace/applications/browser/%.o: CFLAGS += -Ithird_party/bearssl/inc -Ithird_party/shim -Ithird_party/stb

clean:
	rm -rf $(BUILD)

clean-assets:
	rm -f assets/generated/font_8x16.h assets/generated/icons_32.h

run: $(IMAGE)
	$(QEMU) $(IMAGE) -m 256 -serial stdio

gui:
	$(MAKE) clean
	$(MAKE) NOGUI=0

no-gui:
	$(MAKE) clean
	$(MAKE) NOGUI=1

# Auto-generated header dependency files (from -MMD)
-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)

.PHONY: all clean clean-assets run gui no-gui FORCE
