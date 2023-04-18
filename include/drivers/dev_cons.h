#ifndef TESTMACHINE_CONS_H
#define TESTMACHINE_CONS_H

/*
 *  Definitions used by the "cons" device in GXemul.
 *
 *  $Id: dev_cons.h,v 1.2 2006/07/05 05:38:36 debug Exp $
 *  This file is in the public domain.
 */

// #define	DEV_CONS_ADDRESS		0x180003f8
#define ECALL_PRINTS 0x0
#define ECALL_PRINTN 0x1
#define ECALL_PRINTC 0x2
#define ECALL_HALT   0x3
#define ECALL_SCANC  0x4
#define ECALL_SCANN  0x5

#endif /*  TESTMACHINE_CONS_H  */
