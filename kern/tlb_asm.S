#include <asm/asm.h>

LEAF(tlb_out)
	sfence.vma a1, a0
	jr       ra
END(tlb_out)

