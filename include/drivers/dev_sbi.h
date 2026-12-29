#ifndef _DEV_SBI_H
#define _DEV_SBI_H

#define SBI_SET_TIMER 0
#define SBI_CONSOLE_PUTCHAR 1
#define SBI_CONSOLE_GETCHAR 2
#define SBI_CLEAR_IPI 3
#define SBI_SEND_IPI 4
#define SBI_REMOTE_FENCE_I 5
#define SBI_REMOTE_SFENCE_VMA 6
#define SBI_REMOTE_SFENCE_VMA_ASID 7
#define SBI_SHUTDOWN 8

#define SBI_SET_TIMER_EXT 0x54494D45UL
#define SBI_EXT_HSM 0x48534DUL
#define SBI_HSM_HART_START 0

#define SBI_ECALL(__num, __a0, __a1, __a2)                           \
({                                                                  \
    register unsigned long a0 asm("a0") = (unsigned long)(__a0);    \
    register unsigned long a1 asm("a1") = (unsigned long)(__a1);    \
    register unsigned long a2 asm("a2") = (unsigned long)(__a2);    \
    register unsigned long a7 asm("a7") = (unsigned long)(__num);   \
    asm volatile("ecall"                                            \
                 : "+r"(a0)                                         \
                 : "r"(a1), "r"(a2), "r"(a7)                        \
                 : "memory");                                       \
    a0;                                                             \
})

#define SBI_ECALL_EXT(__eid, __fid, __a0, __a1, __a2)               \
({                                                                  \
    register unsigned long a0 asm("a0") = (unsigned long)(__a0);    \
    register unsigned long a1 asm("a1") = (unsigned long)(__a1);    \
    register unsigned long a2 asm("a2") = (unsigned long)(__a2);    \
    register unsigned long a6 asm("a6") = (unsigned long)(__fid);   \
    register unsigned long a7 asm("a7") = (unsigned long)(__eid);   \
    asm volatile("ecall"                                            \
                 : "+r"(a0), "+r"(a1)                               \
                 : "r"(a2), "r"(a6), "r"(a7)                        \
                 : "memory");                                       \
    (long)a0;                                                       \
})

#define SBI_ECALL_0(__num) SBI_ECALL(__num, 0, 0, 0)
#define SBI_ECALL_1(__num, __a0) SBI_ECALL(__num, __a0, 0, 0)
#define SBI_ECALL_2(__num, __a0, __a1) SBI_ECALL(__num, __a0, __a1, 0)

#define SBI_PUTCHAR(__a0) SBI_ECALL_1(SBI_CONSOLE_PUTCHAR, __a0)
#define SBI_GETCHAR SBI_ECALL_0(SBI_CONSOLE_GETCHAR)
#define SBI_TIMER(__lo, __hi) SBI_ECALL_2(SBI_SET_TIMER, __lo, __hi)
#define SBI_HALT SBI_ECALL_0(SBI_SHUTDOWN)
#define SBI_HART_START(__hartid, __addr, __opaque) \
    SBI_ECALL_EXT(SBI_EXT_HSM, SBI_HSM_HART_START, __hartid, __addr, __opaque)

#endif
