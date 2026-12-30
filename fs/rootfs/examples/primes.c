#include <stdio.h>

#define LIMIT 50

int composite[LIMIT + 1];

int main(void) {
    for (int i = 2; i * i <= LIMIT; i++) {
        if (!composite[i]) {
            for (int j = i * i; j <= LIMIT; j += i) {
                composite[j] = 1;
            }
        }
    }
    for (int i = 2; i <= LIMIT; i++) {
        if (!composite[i]) {
            printf("%d\n", i);
        }
    }
    return 0;
}
