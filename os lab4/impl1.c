#include "contracts.h"

static char out_buf[64];   

float pi(int k){
    if (k < 0)
        return -1.0f;              
    float sum = 0.0f;
    float sign = 1.0f;
    for (int i = 0; i < k; i++) {
        sum += sign / (float)(2 * i + 1);
        sign = -sign;              
    }
    return 4.0f * sum;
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
        tmp[n++] = (char)('0' + (v & 1ULL));
        v >>= 1;                    
    } while (v > 0);
    while (n > 0)
        out_buf[pos++] = tmp[--n];  
    out_buf[pos] = '\0';
    return out_buf;
}
