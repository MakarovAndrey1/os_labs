#include <stdlib.h>   
#include <string.h>   
#include <errno.h>
#include <unistd.h>

#define CHUNK 4096


static int write_all(int fd, const char *buf, size_t len)
{
    size_t done = 0;
    while (done < len) {
        ssize_t w = write(fd, buf + done, len - done);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        done += (size_t)w;
    }
    return 0;
}

static int utoa(char *dst, unsigned long long v)
{
    char tmp[24];
    int n = 0;
    do {
        tmp[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v > 0);
    for (int i = 0; i < n; i++)
        dst[i] = tmp[n - 1 - i];
    return n;
}

static void print_float(int fd, float f)
{
    char buf[48];
    int pos = 0;

    if (f < 0) {
        buf[pos++] = '-';
        f = -f;
    }
    long long scaled = (long long)((double)f * 1000000.0 + 0.5);
    long long ip = scaled / 1000000;
    long long fp = scaled % 1000000;

    pos += utoa(buf + pos, (unsigned long long)ip);
    buf[pos++] = '.';
    for (int div = 100000; div >= 1; div /= 10)
        buf[pos++] = (char)('0' + (fp / div) % 10);
    buf[pos++] = '\n';

    write_all(fd, buf, (size_t)pos);
}

int main(void)
{
    size_t cap = CHUNK, len = 0;
    char *data = malloc(cap);
    if (data == NULL) {
        write_all(2, "child: malloc failed\n", 21);
        return 1;
    }

    for (;;) {
        if (len == cap) {
            char *tmp = realloc(data, cap * 2);
            if (tmp == NULL) {
                write_all(2, "child: realloc failed\n", 22);
                free(data);
                return 1;
            }
            data = tmp;
            cap *= 2;
        }
        ssize_t n = read(STDIN_FILENO, data + len, cap - len);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            write_all(2, "child: read error\n", 18);
            free(data);
            return 1;
        }
        if (n == 0)
            break;   
        len += (size_t)n;
    }
    size_t i = 0;
    while (i < len) {
        size_t line_end = i;
        while (line_end < len && data[line_end] != '\n')
            line_end++;

        float sum = 0.0f;
        int count = 0;
        int bad = 0;
        size_t p = i;

        while (p < line_end) {
            while (p < line_end &&
                   (data[p] == ' ' || data[p] == '\t' || data[p] == '\r'))
                p++;
            if (p >= line_end)
                break;

            errno = 0;
            char *end;
            float value = strtof(data + p, &end);

            if (end == data + p) {
                write_all(2, "child: invalid token in line\n", 29);
                bad = 1;
                while (p < line_end && data[p] != ' ' && data[p] != '\t')
                    p++;
                continue;
            }
            if (errno == ERANGE) {
                write_all(2, "child: number out of float range\n", 33);
                errno = 0;
            }
            sum += value;
            count++;
            p = (size_t)(end - data);
        }

        if (count > 0) {
            print_float(STDOUT_FILENO, sum);
        } else if (!bad) {
            write_all(2, "child: empty line\n", 18);
        }

        i = (line_end < len) ? line_end + 1 : line_end;
    }

    free(data);
    return 0;
}
