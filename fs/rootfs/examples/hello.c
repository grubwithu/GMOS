#include <stdio.h>
#include <unistd.h>

int main(int argc, char **argv) {
    printf("Hello from GMOS native RV32IM cc! (pid=0x%x)\n", getpid());
    printf("argc=%d:", argc);
    for (int i = 0; i < argc; i++) {
        printf(" [%d]='%s'", i, argv[i]);
    }
    printf("\n");
    return 0;
}
