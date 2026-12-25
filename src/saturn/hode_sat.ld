/*
 * hode_sat's memory, high work RAM (docs/saturn_boot.txt 4,
 * docs/saturn_engine.txt): the program from 06004000H, as IP.BIN's 1st
 * read address says, then the C library's own small heap, then the
 * memory box's high pool (arena_platformReserve), then the stack at
 * the top. Below 06004000H is the boot ROM's: vectors, its work area,
 * the stacks it starts with, IP.BIN.
 */

OUTPUT_FORMAT("elf32-sh")
ENTRY(start)

MEMORY {
	hwram (rwx) : ORIGIN = 0x06004000, LENGTH = 0x000FC000
}

SECTIONS {
	.text : {
		KEEP(*(.text.start))
		*(.text .text.*)
	} > hwram
	.rodata : ALIGN(4) {
		*(.rodata .rodata.*)
	} > hwram
	/* run by satStart() (sat_start.cpp) before satMain() */
	.init_array : ALIGN(4) {
		__init_array_start = .;
		KEEP(*(SORT(.init_array.*) .init_array))
		KEEP(*(SORT(.ctors.*) .ctors))
		__init_array_end = .;
	} > hwram
	.data : ALIGN(4) {
		*(.data .data.*)
		. = ALIGN(4);
	} > hwram
	.bss (NOLOAD) : ALIGN(4) {
		__bss_start = .;
		*(.bss .bss.*)
		*(COMMON)
		. = ALIGN(4);
		__bss_end = .;
	} > hwram
	/* newlib's malloc, for its FILEs and the like (_sbrk) */
	.libheap (NOLOAD) : ALIGN(16) {
		__lib_heap_start = .;
		. += 0x4000;
		__lib_heap_end = .;
	} > hwram
	__heap_start = .;
	__stack_top = 0x06100000;
	__heap_end = __stack_top - 0x8000;	/* 32 KB of stack */
	/* the same as C sees them: SH ELF puts a _ before every C name */
	___init_array_start = __init_array_start;
	___init_array_end = __init_array_end;
	___lib_heap_start = __lib_heap_start;
	___lib_heap_end = __lib_heap_end;
	___heap_start = __heap_start;
	___heap_end = __heap_end;
	/DISCARD/ : { *(.comment) *(.eh_frame) *(.note*) }
}
