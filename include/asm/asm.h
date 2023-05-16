#include <asm/csrdef.h>
#include <asm/regdef.h>

/*
 * LEAF - declare leaf routine
 */
#define LEAF(name) \
    .align 4; \
    .global name; \
    .type name, @function; \
name:
/*
 * NESTED - declare nested routine entry point
 */
#define NESTED(symbol, framesize, rpc)                                                             \
	.global symbol;                                                                             \
	.align 2;                                                                                  \
	.type symbol, @function;                                                                   \
	symbol:
	//.frame sp, framesize, rpc

/*
 * END - mark end of function
 */
#define END(name) \
    .size name, .-name

#define EXPORT(symbol)                                                                             \
	.global symbol;                                                                           \
symbol:

#define FEXPORT(symbol)                                                                            \
	.globl symbol;                                                                             \
	.type symbol, @function;                                                                   \
	symbol:
