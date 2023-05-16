#include <env.h>
#include <pmap.h>
#include <printk.h>
#include <drivers/dev_sbi.h>
#include <asm/csrdef.h>
#include <trap.h>
#include <sched.h>
#include <kclock.h>

// extern void handle_int(void);
// extern void handle_tlb(void);
// extern void handle_sys(void);
// extern void handle_mod(void);
extern void handle_reserved(void);
void handle_time_int();

extern void exception_handlers();
void _exception_handlers();
/* Overview:
 *   The fallback handler when an unknown exception code is encountered.
 *   'genex.S' wraps this function in 'handle_reserved'.
 */
void do_reserved(struct Trapframe *tf) {
	print_tf(tf);
	panic("Unknown ExcCode 0x%X", (tf->scause));
}

void handle_time_int(struct Trapframe *tf) {
    // printk("Got Time int\n");
    if (curenv) {
        curenv->env_tf = *tf;
    }
    schedule(0);
    *tf = curenv->env_tf;
    // printk("Running Env %d\n", curenv->env_id);
    clock_set_next_event();
}

void _exception_handlers(struct Trapframe *tf) {
    u_int isInt = tf->scause >> 31;
    if (isInt) {
        switch (tf->scause & 0x7FFFFFFFUL)
        {
        case 0x5:
            handle_time_int(tf);
            break;
        
        default:
            do_reserved(tf);
            break;
        }
    }
}

void trap_begin(void) {
    u_int stvec = ((u_int)exception_handlers & 0xFFFFFFFCUL);
    asm("csrrw x0, stvec, %0" : :"r"(stvec));
    clock_init();
}
