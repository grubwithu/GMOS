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
	/* Step 1: Call push_off() to disable local interrupts before acquiring the lock.
	 * Step 2: Panic if spin_holding(lk) is already true (prevent recursive deadlock).
	 * Step 3: Spin using __sync_lock_test_and_set(&lk->locked, 1) until previous value is 0.
	 * Step 4: Issue __sync_synchronize() and record lk->cpu = (int)cpuid().
	 */
	/* Exercise EL1.4: Your code here. (3/4) */
	(void)lk;
}

void spin_unlock(struct Spinlock *lk) {
	/* Step 1: Panic if !spin_holding(lk).
	 * Step 2: Reset lk->cpu = -1, issue __sync_synchronize(), and release lock via
	 *         __sync_lock_release(&lk->locked).
	 * Step 3: Call pop_off() to restore local interrupt state.
	 */
	/* Exercise EL1.4: Your code here. (4/4) */
	(void)lk;
}
