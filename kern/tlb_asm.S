#include <asm/asm.h>

LEAF(tlb_out)
	sfence.vma
	jr       ra
END(tlb_out)

