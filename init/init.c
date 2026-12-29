#include <asm/asm.h>
#include <cpu.h>
#include <env.h>
#include <plic.h>
#include <pmap.h>
#include <printk.h>
#include <kclock.h>
#include <sched.h>
#include <trap.h>
#include <disk.h>

void printLogo(void);

void riscv_init(u_int hartid) {
	printk("\nStarting on Hart %u...\n", hartid);
	// lab2:
	riscv_detect_memory();
	riscv_vm_init();
	page_init();
	// physical_memory_manage_check();
	// page_check();
	riscv_mmu_enable();
	// riscv_mmu_test();
	// lab3:
	env_init();
	plic_init();
	trap_begin();

	// lab6:
	ENV_CREATE(user_icode);  // This must be the first env!
	// lab5:
	// ENV_CREATE(user_fstest);
	ENV_CREATE(fs_serv);  // This must be the second env!
	ENV_CREATE(net_serv); // EL05: microkernel network stack server (envs[2])
	printLogo();

	// EL01 SMP: boot secondary harts after kernel structures & MMU are ready
	smp_start_secondary_harts();

	clock_init();
	schedule(0);
}

void riscv_secondary_init(u_int hartid) {
	riscv_mmu_enable_secondary();
	trap_begin();
	clock_init();
	printk("SMP: Hart %u online.\n", hartid);
	__sync_fetch_and_add(&ncpu_online, 1);
	schedule(0);
}

void printLogo() {
	printk("\n");
	printk(" $$$$$$\\  $$\\      $$\\  $$$$$$\\   $$$$$$\\  \n");
	printk("$$  __$$\\ $$$\\    $$$ |$$  __$$\\ $$  __$$\\ \n");
	printk("$$ /  \\__|$$$$\\  $$$$ |$$ /  $$ |$$ /  \\__|\n");
	printk("$$ |$$$$\\ $$\\$$\\$$ $$ |$$ |  $$ |\\$$$$$$\\  \n");
	printk("$$ |\\_$$ |$$ \\$$$  $$ |$$ |  $$ | \\____$$\\ \n");
	printk("$$ |  $$ |$$ |\\$  /$$ |$$ |  $$ |$$\\   $$ |\n");
	printk("\\$$$$$$  |$$ | \\_/ $$ | $$$$$$  |\\$$$$$$  |\n");
	printk(" \\______/ \\__|     \\__| \\______/  \\______/ \n");
	printk("\n\n");
}


