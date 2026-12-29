OUTPUT_ARCH(riscv)

ENTRY(_start)

SECTIONS {
    kernel_start = .;
    . = 0x80200000;
    .text : {
        *(.boot)
        *(.text .text*)
    }

    .rodata : {
        *(.rodata .rodata*)
    }

    .data : {
        *(.data .data* .sdata .sdata*)
    }

    .bss  : {
        *(.bss .bss* .sbss .sbss*)
    }
    bss_end = .;
    . = 0x805FF000;
    kpgdir = .;
    . = 0x80600000;
    end = . ;
}