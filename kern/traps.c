#include <env.h>
#include <pmap.h>
#include <printk.h>
#include <drivers/dev_sbi.h>
#include <asm/csrdef.h>
#include <trap.h>
#include <sched.h>
#include <kclock.h>

void handle_time_int();

extern void exception_handlers();
void _exception_handlers();
/* Overview:
 *   The fallback handler when an unknown exception code is encountered.
 *   'genex.S' wraps this function in 'handle_reserved'.
 */
void handle_reserved(struct Trapframe *tf) {
	// print_tf(tf);
	panic("Unknown ExcCode 0x%X", (tf->scause));
}

void handle_syscall(struct Trapframe *tf) {
    do_syscall(tf);
}

void handle_mem_cow(struct Trapframe *tf) {
    if (tf->stval >= UTOP) {
        panic("ERROR: Memory cannot be read or written.");
        halt();
    } else {
        do_tlb_mod(tf);
    }
}

void handle_time_int(struct Trapframe *tf) {
    if (curenv) {
        curenv->env_tf = *tf;
    }

    clock_set_next_event();
    schedule(0);
    // printk("Running Env %d\n", curenv->env_id);
    panic("Unreachable Line\n");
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
            handle_reserved(tf);
            break;
        }
    } else {
        switch (tf->scause)
        {
        case 0x8: // Environment call from U-mode
            handle_syscall(tf);
            break;
        case 0xf: // Store/AMO page fault
            handle_mem_cow(tf);
            break;
        default:
            handle_reserved(tf);
            break;
        }
    }
}

void trap_begin(void) {
    u_int stvec = ((u_int)exception_handlers & 0xFFFFFFFCUL);
    asm("csrrw x0, stvec, %0" : :"r"(stvec));
}
