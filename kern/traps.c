#include <env.h>
#include <plic.h>
#include <pmap.h>
#include <printk.h>
#include <drivers/dev_sbi.h>
#include <asm/csrdef.h>
#include <trap.h>
#include <sched.h>
#include <kclock.h>

void handle_time_int(struct Trapframe *tf);

extern void exception_handlers();
void _exception_handlers(struct Trapframe *tf);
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

void handle_store_fault(struct Trapframe *tf) {
    if (tf->stval >= UTOP) {
        panic("ERROR: Memory cannot be read or written at 0x%08x (epc=0x%08x)", tf->stval, tf->sepc);
        halt();
    }
    Pte *pte = NULL;
    if (page_lookup(curenv->env_pgdir, tf->stval, &pte) != NULL && (*pte & PTE_V)) {
        do_tlb_mod(tf);
    } else {
        passive_alloc(tf->stval, curenv->env_pgdir, curenv->env_asid);
    }
}

void handle_load_fault(struct Trapframe *tf) {
    if (tf->stval >= UTOP) {
        panic("ERROR: Illegal load page fault at 0x%08x (epc=0x%08x)", tf->stval, tf->sepc);
        halt();
    }
    Pte *pte = NULL;
    if (page_lookup(curenv->env_pgdir, tf->stval, &pte) != NULL && (*pte & PTE_V)) {
        panic("ERROR: Permission fault on load at 0x%08x (pte=0x%08x, epc=0x%08x)", tf->stval, *pte, tf->sepc);
    }
    passive_alloc(tf->stval, curenv->env_pgdir, curenv->env_asid);
}

void ipc_tick_timeouts(void);

void handle_time_int(struct Trapframe *tf) {
    if (curenv) {
        curenv->env_tf = *tf;
    }

    if (cpuid() == 0) {
        ipc_tick_timeouts();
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
        case 0x9:
            if (curenv) {
                curenv->env_tf = *tf;
            }
            plic_handle_irq();
            if (curenv == NULL) {
                schedule(0);
            }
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
        case 0xd: // Load page fault
            handle_load_fault(tf);
            break;
        case 0xf: // Store/AMO page fault
            handle_store_fault(tf);
            break;
        default:
            handle_reserved(tf);
            break;
        }
    }
}

void trap_begin(void) {
    u_int stvec = ((u_int)exception_handlers & 0xFFFFFFFCUL);
    asm volatile("csrrw x0, stvec, %0" : :"r"(stvec));
    u_int cnt_en = 0x7;
    asm volatile("csrw scounteren, %0" : :"r"(cnt_en));
}
