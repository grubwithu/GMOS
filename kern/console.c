#include <console.h>
#include <drivers/dev_sbi.h>

void printcharc(char ch) {
    SBI_PUTCHAR(ch);
}

int scancharc(void) {
    return SBI_GETCHAR;
}

void halt(void) {
    return SBI_HALT;
}
