#include <drivers/dev_sbi.h>
#include <kclock.h>
#include <printk.h>
#include <asm/csrdef.h>

void clock_init(void) {
    asm("csrrs x0, sie, %0" : :"r"(INT_TIME));
    asm("csrrs x0, sip, %0" : :"r"(INT_TIME));
    // asm("csrrs x0, sstatus, %0" : :"r"(SSTATUS_SIE));
    clock_set_next_event();
}

u_int get_current_time(u_int* hi) {
    u_int lo, hi1, hi2;
    do {
        asm volatile("rdtimeh %0" : "=r"(hi1));
        asm volatile("rdtime %0" : "=r"(lo));
        asm volatile("rdtimeh %0" : "=r"(hi2));
    } while (hi1 != hi2);
    *hi = hi1;
    return lo;
}

void clock_set_next_event(void) {
    u_int current_time, current_timeh;
    current_time = get_current_time(&current_timeh);
    uint64_t next = (((uint64_t)current_timeh << 32) | current_time) + CLOCK_TIME_INCREASE;
    // asm("csrrc x0, sstatus, %0" : :"r"(SSTATUS_SPIE));
    SBI_TIMER((u_int)next, (u_int)(next >> 32));
    asm("csrrs x0, sstatus, %0" : :"r"(SSTATUS_SIE));
}
