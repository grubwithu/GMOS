#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Node {
    int val;
    struct Node *next;
};

void reverse_str(char *s) {
    char *l = s;
    char *r = s + strlen(s) - 1;
    while (l < r) {
        char t = *l;
        *l++ = *r;
        *r-- = t;
    }
}

int main(void) {
    struct Node *head = NULL;
    for (int i = 1; i <= 5; i++) {
        struct Node *n = (struct Node *)malloc(sizeof(struct Node));
        n->val = i * 10;
        n->next = head;
        head = n;
    }

    int sum = 0;
    struct Node *cur = head;
    while (cur != NULL) {
        sum += cur->val;
        struct Node *nx = cur->next;
        free(cur);
        cur = nx;
    }

    char word[16] = "RV32IM-CC";
    reverse_str(word);
    printf("list_sum=%d reversed='%s'\n", sum, word);
    return (sum == 150) ? 0 : 1;
}
