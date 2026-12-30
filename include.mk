# ENDIAN is either EL (little endian) or EB (big endian)
ENDIAN         := EL

# Auto-detect toolchain: prefer riscv64-unknown-elf-gcc if installed, otherwise use clang + lld.
# Override explicitly with: make TOOLCHAIN=gcc or make TOOLCHAIN=clang
ifeq ($(TOOLCHAIN),)
  ifneq ($(shell which riscv64-unknown-elf-gcc 2>/dev/null),)
    TOOLCHAIN  := gcc
  else
    TOOLCHAIN  := clang
  endif
endif

ifeq ($(TOOLCHAIN),gcc)
  CROSS_COMPILE  := riscv64-unknown-elf-
  CC             := $(CROSS_COMPILE)gcc
  CFLAGS         += --std=gnu99 -D__riscv_endian__=$(ENDIAN) -fno-pic -ffreestanding -fno-stack-protector -fno-builtin -Wa,-fPIC -Wall -march=rv32ima_zicsr -mabi=ilp32
  LD             := $(CROSS_COMPILE)ld
  LDFLAGS        += -$(ENDIAN) -G 0 -static -n -nostdlib --fatal-warnings -m elf32lriscv --no-warn-rwx-segments
  OBJDUMP        := $(CROSS_COMPILE)objdump
else
  CC             := clang
  CFLAGS         += --target=riscv32 --std=gnu99 -D__riscv_endian__=$(ENDIAN) -fno-pic -ffreestanding -fno-stack-protector -fno-builtin -Wall -march=rv32ima_zicsr -mabi=ilp32 -Wno-int-conversion -Wno-incompatible-pointer-types
  LD             := $(or $(shell which ld.lld ld.lld-21 ld.lld-20 ld.lld-19 ld.lld-18 2>/dev/null | head -n 1),ld.lld)
  LDFLAGS        += -static -n -nostdlib -m elf32lriscv
  OBJDUMP        := $(or $(shell which llvm-objdump 2>/dev/null),objdump)
endif

HOST_CC        := cc
HOST_CFLAGS    += --std=gnu99 -O2 -Wall
HOST_ENDIAN    := $(shell lscpu | grep -iq 'little endian' && echo EL || echo EB)

ifneq ($(HOST_ENDIAN), $(ENDIAN))
# CONFIG_REVERSE_ENDIAN is checked in tools/fsformat.c (lab5)
HOST_CFLAGS    += -DCONFIG_REVERSE_ENDIAN
endif
