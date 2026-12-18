#include "contracts.h"

static char out_buf[64];

float pi(int k){
    if (k < 0)
        return -1.0f;
    double prod = 1.0;
    for (int n = 1; n <= k; n++) {
        double m = 2.0 * (double)n;         
        prod *= (m * m) / ((m - 1.0) * (m + 1.0));
    }
    return (float)(2.0 * prod);
}

char *convert(int x){
    int pos = 0;
    unsigned long long v;

    if (x < 0) {
        out_buf[pos++] = '-';
        v = (unsigned long long)(-(long long)x);
    } else {
        v = (unsigned long long)x;
    }

    char tmp[64];
    int n = 0;
    do {
        tmp[n++] = (char)('0' + (v % 3ULL));
        v /= 3ULL;
    } while (v > 0);
    while (n > 0)
        out_buf[pos++] = tmp[--n];
    out_buf[pos] = '\0';
    return out_buf;
}
