#ifndef _SPINLOCK_H_
#define _SPINLOCK_H_

#include <types.h>

struct Spinlock {
	volatile u_int locked;
	const char *name;
	int cpu; // hartid holding this lock, or -1 if unlocked
};

#define SPINLOCK_INIT(lock_name) { .locked = 0, .name = (lock_name), .cpu = -1 }

void spin_init(struct Spinlock *lk, const char *name);
void spin_lock(struct Spinlock *lk);
void spin_unlock(struct Spinlock *lk);
int spin_holding(struct Spinlock *lk);

extern struct Spinlock sched_lock;
extern struct Spinlock pmap_lock;
extern struct Spinlock console_lock;

#endif /* !_SPINLOCK_H_ */
