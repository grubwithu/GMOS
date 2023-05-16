#ifndef __KCLOCK_H_
#define __KCLOCK_H_

#include <types.h>
#define CLOCK_TIME_INCREASE 1000000

void clock_init(void);

void clock_set_next_event(void);

u_int get_current_time(u_int* hi);

#endif