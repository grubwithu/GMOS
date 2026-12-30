OUTPUT_ARCH(riscv)
ENTRY(_sbi_start)

SECTIONS {
    . = 0x80000000;
    .text : {
        *(.text.init)
        *(.text*)
    }
    .rodata : { *(.rodata*) }
    .data : { *(.data*) }
    .bss : { *(.bss*) }
    . = ALIGN(4096);
    _sbi_stacks = .;
    . += 8 * 4096;
}
