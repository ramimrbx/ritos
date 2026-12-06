# SPDX-License-Identifier: GPL-2.0-only
# RitOS SDK: builds one program into a .rbx file.
#
#   make -C sdk APP=examples/hello            -> examples/hello/build/hello.rbx
#   make -C sdk APP=/path/to/myapp TITLE="My App"   -> /path/to/myapp/build/myapp.rbx
#
# APP is a folder with the program's .c / .cpp files and, optionally, an
# icon.png (any size, square works best). Copy the .rbx into RitOS (for
# example into /apps on the disk) and open it: nothing else is needed.

SDK  := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
APP  ?= examples/hello
APPD := $(abspath $(APP))
NAME ?= $(notdir $(APPD))
# Name shown in the start menu and task list (up to 19 characters)
TITLE ?= $(NAME)
OUT  := $(APPD)/build

CC  ?= gcc
CXX ?= g++
LD  ?= ld

ARCH_FLAGS = -m32 -ffreestanding -O2 -fno-pie -fno-pic -fno-stack-protector -nostdlib \
             -fno-builtin -Wall -Wextra -I$(SDK)/include
CFLAGS   += $(ARCH_FLAGS)
CXXFLAGS += $(ARCH_FLAGS) -fno-exceptions -fno-rtti
# Compiler helpers (64-bit division and the like)
LIBGCC := $(shell $(CC) -m32 -print-libgcc-file-name)
# Programs live in their own address space starting at 1 GiB
LOAD_ADDRESS = 0x40000040

C_SRC   := $(wildcard $(APPD)/*.c)
CXX_SRC := $(wildcard $(APPD)/*.cpp)
OBJS    := $(patsubst $(APPD)/%.c,$(OUT)/%.o,$(C_SRC)) $(patsubst $(APPD)/%.cpp,$(OUT)/%.o,$(CXX_SRC))
RUNTIME := $(OUT)/sdk/crt0.o $(OUT)/sdk/runtime.o $(OUT)/sdk/libc.o $(if $(CXX_SRC),$(OUT)/sdk/cxx.o)
ICON    := $(wildcard $(APPD)/icon.png)
PACK    := $(OUT)/sdk/elf_to_rbx

all: $(OUT)/$(NAME).rbx

$(OUT)/%.o: $(APPD)/%.c $(wildcard $(SDK)/include/*.h)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(OUT)/%.o: $(APPD)/%.cpp $(wildcard $(SDK)/include/*.h)
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OUT)/sdk/%.o: $(SDK)/runtime/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(OUT)/sdk/%.o: $(SDK)/runtime/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OUT)/sdk/%.o: $(SDK)/runtime/%.s
	@mkdir -p $(@D)
	$(CC) -m32 -c $< -o $@

$(PACK): $(SDK)/tools/elf_to_rbx.cpp $(SDK)/include/rbx_format.h
	@mkdir -p $(@D)
	g++ -O2 -I$(SDK)/include $< -o $@

$(OUT)/$(NAME).elf: $(OBJS) $(RUNTIME)
	$(LD) -m elf_i386 -nostdlib -e ritos_entry -Ttext $(LOAD_ADDRESS) -o $@ $^ $(LIBGCC)

$(OUT)/icon.argb: $(ICON)
	python3 $(SDK)/tools/png_to_icon.py $< $@

$(OUT)/$(NAME).rbx: $(OUT)/$(NAME).elf $(PACK) $(if $(ICON),$(OUT)/icon.argb)
	$(PACK) --type=program --name="$(TITLE)" $(if $(ICON),--icon=$(OUT)/icon.argb) $< $@

clean:
	rm -rf $(OUT)

.PHONY: all clean
