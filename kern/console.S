#include <asm/asm.h>
#include <drivers/dev_cons.h>

.text
LEAF(printcharc)
    li  a7, ECALL_PRINTC
    ecall
    jr  ra
END(printcharc)


LEAF(halt)
    li  a7, ECALL_HALT
    ecall
    jr  ra
END(halt)



LEAF(scancharc)
    li  a7, ECALL_SCANC
    ecall
    jr  ra
END(scancharc)



