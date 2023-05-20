#include <asm/asm.h>
#include <drivers/dev_rtc.h>
#include <asm/csrdef.h>
#include <stackframe.h>


.text
LEAF(exception_handlers)
	csrrc 	x0, sstatus, SSTATUS_SIE
	SAVE_ALL
	move	a0, sp
	jal		_exception_handlers  # jump to _exception_handlers
	RESTORE_SOME
	li		t0, (SSTATUS_SPP | SSTATUS_SIE | SSTATUS_SPIE)
	csrrc	x0, sstatus, t0
	sret
END(exception_handlers)

LEAF(env_pop_tf)
    mv  	sp, a0
    RESTORE_SOME
	li		t0, (SSTATUS_SPP | SSTATUS_SIE | SSTATUS_SPIE)
	csrrc	x0, sstatus, t0
	sret
END(env_pop_tf)