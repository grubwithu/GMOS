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
    u_int time;
    asm("rdtime %0" : "=r"(time) :);
    asm("rdtimeh %0" : "=r"(*hi) :);
    return time;
}

void clock_set_next_event(void) {
    u_int current_time, current_timeh;
    current_time = get_current_time(&current_timeh);
    // asm("csrrc x0, sstatus, %0" : :"r"(SSTATUS_SPIE));
    SBI_TIMER(current_time + CLOCK_TIME_INCREASE);
    asm("csrrs x0, sstatus, %0" : :"r"(SSTATUS_SIE));
}
