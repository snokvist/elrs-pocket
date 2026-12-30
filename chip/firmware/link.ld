/* SPDX-License-Identifier: GPL-2.0-only */
SECTIONS
{
	. = 0x26000;
	.text : { *(.text.entry) *(.text*) *(.rodata*) *(.data*) *(.bss*) }
	/DISCARD/ : { *(.ARM*) *(.note*) *(.comment) }
}
