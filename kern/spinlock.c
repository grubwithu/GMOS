#include <cpu.h>
#include <printk.h>
#include <spinlock.h>

struct Spinlock sched_lock = SPINLOCK_INIT("sched");
struct Spinlock pmap_lock = SPINLOCK_INIT("pmap");
struct Spinlock console_lock = SPINLOCK_INIT("console");

void spin_init(struct Spinlock *lk, const char *name) {
	lk->locked = 0;
	lk->name = name;
	lk->cpu = -1;
}

int spin_holding(struct Spinlock *lk) {
	return lk->locked && lk->cpu == (int)cpuid();
}

void spin_lock(struct Spinlock *lk) {
	push_off();
	if (spin_holding(lk)) {
		panic("spin_lock: recursive acquire of '%s' on hart %u", lk->name, cpuid());
	}
	while (__sync_lock_test_and_set(&lk->locked, 1) != 0) {
		while (lk->locked) {
			asm volatile("nop");
		}
	}
	__sync_synchronize();
	lk->cpu = (int)cpuid();
}

void spin_unlock(struct Spinlock *lk) {
	if (!spin_holding(lk)) {
		panic("spin_unlock: not holding '%s' on hart %u", lk->name, cpuid());
	}
	lk->cpu = -1;
	__sync_synchronize();
	__sync_lock_release(&lk->locked);
	pop_off();
}
