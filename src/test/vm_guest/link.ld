/*
 * \brief  Linker script of the bare-metal test guests of the VMM
 * \author Ivan Loskutov
 * \date   2026-11-18
 *
 * RAM starts at 0x40000000 on Qemu's virt machine and on Genode's VMM, the
 * image is loaded at RAM + 0x80000.
 */

/*
 * SPDX-License-Identifier: MIT
 */

ENTRY(_start)

SECTIONS
{
	. = 0x40080000;
	.text : { KEEP(*(.text.head)) *(.text .text.*) }
	.rodata : { *(.rodata .rodata.*) }
	.data : { *(.data .data.*) }
	_image_end = .;
	.bss (NOLOAD) : ALIGN(4096) {
		_bss_start = .;
		*(.bss .bss.*) *(COMMON)
		. = ALIGN(8);
		_bss_end = .;
	}
	. = ALIGN(16);
	. += 0x10000;
	_stack_top = .;
	/DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
