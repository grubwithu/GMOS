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
	sret
END(exception_handlers)

LEAF(env_pop_tf)
	mv  	sp, a0
	RESTORE_SOME
	sret
END(env_pop_tf)

LEAF(cpu_idle_enter)
	# Reset sp to kstack_top (a0), mark S-mode (sscratch = 0), enable SSTATUS_SIE,
	# and loop executing wfi until an interrupt arrives.
	# Exercise EL1.3: Your code here. (4/4)
1:
	j   	1b
END(cpu_idle_enter)
