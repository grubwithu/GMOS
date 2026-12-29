#include <cpu.h>
#include <drivers/dev_sbi.h>
#include <kclock.h>
#include <printk.h>
#include <asm/csrdef.h>

void clock_init(void) {
    u_int mask = (cpuid() == 0) ? (INT_TIME | INT_EXT) : INT_TIME;
    asm volatile("csrrs x0, sie, %0" : :"r"(mask));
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
    SBI_TIMER((u_int)next, (u_int)(next >> 32));
}
