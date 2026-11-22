#
# \brief  Bare-metal test guests of the VMM
# \author Ivan Loskutov
# \date   2026-11-18
#
# make -C repos/muesli/src/test/vm_guest OUT=<dir> [<test> ...]
#
# Builds <dir>/vm_guest_<test>, a raw arm64 Linux image for Genode's VMM and
# for Qemu's '-kernel'.
#
# SPDX-License-Identifier: MIT
#

CROSS ?= /usr/local/genode/tool/current/bin/genode-aarch64-
OUT   ?= .
TESTS := $(basename $(filter-out lib.c,$(wildcard *.c)))

CFLAGS := -O2 -g -ffreestanding -fno-builtin -nostdlib -mgeneral-regs-only \
          -fno-stack-protector -Wall -Wextra -Werror -Wl,--no-warn-rwx-segments

all: $(TESTS)

$(TESTS): %: $(OUT)/vm_guest_%

$(OUT)/vm_guest_%.elf: start.S lib.c %.c guest.h link.ld
	mkdir -p $(OUT)
	$(CROSS)gcc $(CFLAGS) -T link.ld start.S lib.c $*.c -o $@

$(OUT)/vm_guest_%: $(OUT)/vm_guest_%.elf
	$(CROSS)objcopy -O binary $< $@

.PHONY: all $(TESTS)
.PRECIOUS: $(OUT)/vm_guest_%.elf
