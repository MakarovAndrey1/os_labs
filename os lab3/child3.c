#define _GNU_SOURCE
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <math.h>
#include <semaphore.h>
#include <sys/mman.h>
#include <sys/stat.h>

struct shm_header {
    size_t data_len;    
    size_t results_len; 
};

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

static void report(const char *what)
{
    write_all(2, what, strlen(what));
    if (errno != 0) {
        write_all(2, ": ", 2);
        const char *e = strerror(errno);
        write_all(2, e, strlen(e));
    }
    write_all(2, "\n", 1);
}

static int put_str(char *dst, int pos, const char *s)
{
    while (*s)
        dst[pos++] = *s++;
    return pos;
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

static int append_result(char *buf, size_t cap, size_t *pos, float f)
{
    char tmp[64];
    int n = 0;

    if (isnan(f)) {
        n = put_str(tmp, 0, "nan");
    } else if (isinf(f) || f >= 9.0e12f || f <= -9.0e12f) {
        if (f < 0)
            tmp[n++] = '-';
        n = put_str(tmp, n, "inf");
    } else {
        if (f < 0) {
            tmp[n++] = '-';
            f = -f;
        }
        long long scaled = (long long)((double)f * 1000000.0 + 0.5);
        long long ip = scaled / 1000000;
        long long fp = scaled % 1000000;
        n += utoa(tmp + n, (unsigned long long)ip);
        tmp[n++] = '.';
        for (int div = 100000; div >= 1; div /= 10)
            tmp[n++] = (char)('0' + (fp / div) % 10);
    }
    tmp[n++] = '\n';

    if (*pos + (size_t)n > cap)
        return -1;              
    memcpy(buf + *pos, tmp, (size_t)n);
    *pos += (size_t)n;
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 4) {
        write_all(2, "child: usage: child <shm_name> <sem_data> <sem_done>\n",
                  53);
        return 1;
    }

    int fd = shm_open(argv[1], O_RDWR, 0);
    if (fd < 0) {
        report("child: shm_open");
        return 1;
    }

    struct stat st;
    if (fstat(fd, &st) < 0) {
        report("child: fstat");
        close(fd);
        return 1;
    }
    if (st.st_size <= (off_t)sizeof(struct shm_header)) {
        write_all(2, "child: shm object too small\n", 28);
        close(fd);
        return 1;
    }
    size_t total = (size_t)st.st_size;

    void *shm = mmap(NULL, total, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);                   
    if (shm == MAP_FAILED) {
        report("child: mmap");
        return 1;
    }

    sem_t *sem_data = sem_open(argv[2], 0);
    sem_t *sem_done = sem_open(argv[3], 0);
    if (sem_data == SEM_FAILED || sem_done == SEM_FAILED) {
        report("child: sem_open");
        munmap(shm, total);
        return 1;
    }

    while (sem_wait(sem_data) < 0) {
        if (errno == EINTR)
            continue;
        report("child: sem_wait");
        sem_close(sem_data);
        sem_close(sem_done);
        munmap(shm, total);
        return 1;
    }

    struct shm_header *hdr = (struct shm_header *)shm;
    char *data = (char *)shm + sizeof(*hdr);
    size_t dlen = hdr->data_len;

    size_t results_cap = total - sizeof(*hdr) - dlen;
    char *results = data + dlen;
    size_t pos = 0;

    size_t i = 0;
    while (i < dlen) {
        size_t line_end = i;
        while (line_end < dlen && data[line_end] != '\n')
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
            if (append_result(results, results_cap, &pos, sum) < 0) {
                write_all(2, "child: results area overflow\n", 29);
                sem_close(sem_data);
                sem_close(sem_done);
                munmap(shm, total);
                return 1;
            }
        } else if (!bad) {
            write_all(2, "child: empty line\n", 18);
        }

        i = (line_end < dlen) ? line_end + 1 : dlen;
    }

    hdr->results_len = pos;      
    while (sem_post(sem_done) < 0) {
        if (errno == EINTR)
            continue;
        report("child: sem_post");
        sem_close(sem_data);
        sem_close(sem_done);
        munmap(shm, total);
        return 1;
    }

    sem_close(sem_data);
    sem_close(sem_done);
    munmap(shm, total);
    return 0;
}
