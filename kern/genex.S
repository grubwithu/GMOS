#include <asm/asm.h>
#include <drivers/dev_rtc.h>
#include <asm/csrdef.h>
#include <stackframe.h>


LEAF(exception_handlers)
	SAVE_ALL
	move	a0, sp
	jal		_exception_handlers  # jump to _exception_handlers
	RESTORE_SOME
	sret
END(exception_handlers)
