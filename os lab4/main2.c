#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
#include "contracts.h"

typedef float (*pi_fn)(int);
typedef char *(*convert_fn)(int);

int main(void){
    char line[256];
    void *h1 = dlopen("./libimpl1.so", RTLD_NOW);
    if (h1 == NULL) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 1; }
    void *h2 = dlopen("./libimpl2.so", RTLD_NOW);
    if (h2 == NULL) {
        fprintf(stderr, "dlopen: %s\n", dlerror());
        dlclose(h1);
        return 1;
    }

    void *active = h1;              
    int cur = 1;

    for (;;) {
        if (fgets(line, sizeof line, stdin) == NULL)
            break;
        line[strcspn(line, "\n")] = '\0';
        if (line[0] == '\0')
            continue;

        char *tok = strtok(line, " \t");
        if (tok == NULL)
            continue;

        if (strcmp(tok, "0") == 0) {
            active = (cur == 1) ? h2 : h1;
            cur = (cur == 1) ? 2 : 1;
            printf("switched to impl%d\n", cur);
            continue;
        }

        if (strcmp(tok, "1") == 0) {
            dlerror();
            pi_fn f = (pi_fn)dlsym(active, "pi");
            const char *err = dlerror();
            if (err != NULL) { fprintf(stderr, "dlsym: %s\n", err); continue; }
            char *arg = strtok(NULL, " \t");
            if (arg == NULL) { printf("error: expected k\n"); continue; }
            char *end;
            long k = strtol(arg, &end, 10);
            if (*end != '\0' || k < 0) { printf("error: bad k\n"); continue; }
            printf("%f\n", f((int)k));
        } else if (strcmp(tok, "2") == 0) {
            dlerror();
            convert_fn f = (convert_fn)dlsym(active, "convert");
            const char *err = dlerror();
            if (err != NULL) { fprintf(stderr, "dlsym: %s\n", err); continue; }
            char *arg = strtok(NULL, " \t");
            if (arg == NULL) { printf("error: expected x\n"); continue; }
            char *end;
            long x = strtol(arg, &end, 10);
            if (*end != '\0') { printf("error: bad x\n"); continue; }
            printf("%s\n", f((int)x));
        } else {
            printf("error: unknown command\n");
        }
    }

    dlclose(h1);
    dlclose(h2);
    return 0;
}
