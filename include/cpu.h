#ifndef _CPU_H_
#define _CPU_H_

#define NCPU 4
#define KSTACK_SIZE 16384 // 16 KiB per hart (must be a power of 2)

#define CPU_HARTID 0
#define CPU_KSTACK_TOP 4

#ifndef __ASSEMBLER__

#include <mmu.h>
#include <types.h>

struct Env;
struct Trapframe;

struct Cpu {
	u_int hartid;		   // offset 0
	u_long kstack_top;	   // offset 4
	struct Env *cpu_env;	   // offset 8
	Pde *cpu_pgdir;		   // offset 12
	struct Trapframe *tf_temp; // offset 16
	int sched_cnt;		   // offset 20
	int ncli;		   // offset 24: push_off nesting depth
	int intena;		   // offset 28: SIE state before first push_off
};

extern struct Cpu cpus[NCPU];
extern u_char kstacks[NCPU][KSTACK_SIZE];
extern volatile u_int ncpu_online;

static inline struct Cpu *this_cpu(void) {
	struct Cpu *c;
	asm volatile("mv %0, tp" : "=r"(c));
	return c;
}

static inline u_int cpuid(void) {
	return this_cpu()->hartid;
}

void push_off(void);
void pop_off(void);
void smp_start_secondary_harts(void);

extern void _start_secondary(void);
extern void cpu_idle_enter(u_long kstack_top) __attribute__((noreturn));

#endif /* !__ASSEMBLER__ */
#endif /* !_CPU_H_ */
