#ifndef _csrdef_h_
#define _csrdef_h_

#define MSTATUS_MIE         (1 << 3)
#define SSTATUS_SUM         (1 << 18)
#define SSTATUS_SIE         (1 << 1)
#define SSTATUS_SPIE        (1 << 5)
#define SSTATUS_SPP         (1 << 8)
#define INT_TIME            (1 << 5)
#define INT_EXT             (1 << 9)
#define SATP_MODE_SV32      (1UL << 31)

#endif
