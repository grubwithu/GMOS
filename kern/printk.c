#include <console.h>
#include <print.h>
#include <printk.h>
#include <spinlock.h>
#include <trap.h>

void outputk(void *data, const char *buf, size_t len) {
	for (int i = 0; i < len; i++) {
		printcharc(buf[i]);
	}
}

void printk(const char *fmt, ...) {
	int need_lock = !spin_holding(&console_lock);
	if (need_lock) {
		spin_lock(&console_lock);
	}
	va_list ap;
	va_start(ap, fmt);
	vprintfmt(outputk, NULL, fmt, ap);
	va_end(ap);
	if (need_lock) {
		spin_unlock(&console_lock);
	}
}

void print_tf(struct Trapframe *tf) {
	for (int i = 0; i < sizeof(tf->regs) / sizeof(tf->regs[0]); i++) {
		printk("$%2d = %08x\n", i, tf->regs[i]);
	}
	printk("SSTATUS   = %08x\n", tf->sstatus);
	printk("SEPC      = %08x\n", tf->sepc);
	printk("SCAUSE    = %08x\n", tf->scause);
	printk("STVAL     = %08x\n", tf->stval);
	printk("SIP       = %08x\n", tf->sip);
	printk("SIE       = %08x\n", tf->sie);
}
