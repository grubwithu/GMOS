# This user-space program makes MIPS overflow exception.
#
# To test this manually:
# - Add the following one line in init/init.c:
#	ENV_CREATE(user_bare_overflow);
# - Then build the kernel with `make`

.text
.globl _start
_start:
	li      x10, 0x80000000
	li 		x5, 0xFFFF
	add    x11, x10, x5 # overflow