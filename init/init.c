#include <asm/asm.h>
#include <env.h>
#include <kclock.h>
#include <pmap.h>
#include <printk.h>
#include <trap.h>

// When build with 'make test lab=?_?', we will replace your 'mips_init' with a generated one from
// 'tests/lab?_?'.
#ifdef MOS_INIT_OVERRIDDEN
#include <generated/init_override.h>
#else

void riscv_init() {
	printk("\nStarting...\n");
	// lab2:
	riscv_detect_memory();
	riscv_vm_init();
	page_init();
	// physical_memory_manage_check();
	// page_check();
	riscv_mmu_enable();
	//riscv_mmu_test();
	
	

	// lab3:
	// env_init();

	// lab3:
	// ENV_CREATE_PRIORITY(user_bare_loop, 1);
	// ENV_CREATE_PRIORITY(user_bare_loop, 2);

	// lab4:
	// ENV_CREATE(user_tltest);
	// ENV_CREATE(user_fktest);
	// ENV_CREATE(user_pingpong);

	// lab6:
	// ENV_CREATE(user_icode);  // This must be the first env!

	// lab5:
	// ENV_CREATE(user_fstest);
	// ENV_CREATE(fs_serv);  // This must be the second env!
	// ENV_CREATE(user_devtst);

	// lab3:
	// kclock_init();
	// enable_irq();
	printLogo();
	halt();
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

#endif
