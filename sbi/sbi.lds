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
    . = ALIGN(16);
    . += 4096;
    _sbi_stack_top = .;
}
