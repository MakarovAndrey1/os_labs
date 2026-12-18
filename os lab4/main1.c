#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "contracts.h"

int main(void){
    char line[256];

    for (;;) {
        if (fgets(line, sizeof line, stdin) == NULL)
            break;                          
        line[strcspn(line, "\n")] = '\0';   
        if (line[0] == '\0')
            continue;

        char *tok = strtok(line, " \t");
        if (tok == NULL)
            continue;

        if (strcmp(tok, "1") == 0) {
            /* команда 1: pi(k) */
            char *arg = strtok(NULL, " \t");
            if (arg == NULL) { printf("error: expected k\n"); continue; }
            char *end;
            long k = strtol(arg, &end, 10);
            if (*end != '\0' || k < 0) { printf("error: bad k\n"); continue; }
            printf("%f\n", pi((int)k));
        } else if (strcmp(tok, "2") == 0) {
            /* команда 2: convert(x) */
            char *arg = strtok(NULL, " \t");
            if (arg == NULL) { printf("error: expected x\n"); continue; }
            char *end;
            long x = strtol(arg, &end, 10);
            if (*end != '\0') { printf("error: bad x\n"); continue; }
            printf("%s\n", convert((int)x));
        } else {
            printf("error: unknown command\n");
        }
    }
    return 0;
}
