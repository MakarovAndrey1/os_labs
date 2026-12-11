#define _GNU_SOURCE
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>

#define SEQ_THRESHOLD 8   

static int  max_threads   = 1;
static int  hw_ncpu       = 1;   
static long total_created = 0;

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

static void print_uint(int fd, unsigned long long v)
{
    char buf[24];
    write_all(fd, buf, (size_t)utoa(buf, v));
}

static void print_double(int fd, double v)
{
    char buf[80];
    int pos = 0;

    if (v != v) { write_all(fd, "nan\n", 4); return; }
    if (v < 0) { buf[pos++] = '-'; v = -v; }

    if (v > 1e15 || (v != 0.0 && v < 1e-4)) {
        int exp10 = 0;
        while (v >= 10.0) { v /= 10.0; exp10++; }
        while (v < 1.0)   { v *= 10.0; exp10--; }
        long long ip = (long long)v;
        double frac = v - (double)ip;
        buf[pos++] = (char)('0' + ip);
        buf[pos++] = '.';
        for (int i = 0; i < 6; i++) {
            frac *= 10.0;
            int d = (int)frac; if (d > 9) d = 9;
            buf[pos++] = (char)('0' + d);
            frac -= d;
        }
        buf[pos++] = 'e';
        buf[pos++] = (exp10 < 0) ? '-' : '+';
        int e = (exp10 < 0) ? -exp10 : exp10;
        if (e < 10) buf[pos++] = '0';
        pos += utoa(buf + pos, (unsigned long long)e);
        buf[pos++] = '\n';
        write_all(fd, buf, (size_t)pos);
        return;
    }

    long long ip = (long long)v;
    double frac = v - (double)ip;
    pos += utoa(buf + pos, (unsigned long long)ip);
    buf[pos++] = '.';
    for (int i = 0; i < 10; i++) {
        frac *= 10.0;
        int d = (int)frac; if (d > 9) d = 9;
        buf[pos++] = (char)('0' + d);
        frac -= d;
    }
    buf[pos++] = '\n';
    write_all(fd, buf, (size_t)pos);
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

static void fatal(const char *what)
{
    report(what);
    exit(1);
}

static char *read_all(int fd, size_t *out_len)
{
    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    if (buf == NULL)
        return NULL;
    for (;;) {
        if (len == cap) {
            char *tmp = realloc(buf, cap * 2);
            if (tmp == NULL) { free(buf); return NULL; }
            buf = tmp; cap *= 2;
        }
        ssize_t r = read(fd, buf + len, cap - len);
        if (r < 0) {
            if (errno == EINTR) continue;
            free(buf);
            return NULL;
        }
        if (r == 0) break;
        len += (size_t)r;
    }
    if (len == cap) {
        char *tmp = realloc(buf, cap + 1);
        if (tmp == NULL) { free(buf); return NULL; }
        buf = tmp;
    }
    buf[len] = '\0';
    *out_len = len;
    return buf;
}

static double *build_minor(const double *m, int n, int col) {
    double *r = malloc(sizeof(double) * (size_t)(n - 1) * (size_t)(n - 1));
    if (r == NULL)
        return NULL;
    int k = 0;
    for (int i = 1; i < n; i++)
        for (int j = 0; j < n; j++) {
            if (j == col) continue;
            r[k++] = m[(size_t)i * n + j];
        }
    return r;
}

static double det_seq(const double *m, int n) {
    if (n == 1) return m[0];
    if (n == 2) return m[0] * m[3] - m[1] * m[2];

    double sum = 0.0;
    for (int j = 0; j < n; j++) {
        double sign = (j & 1) ? -1.0 : 1.0;
        double *minor = build_minor(m, n, j);
        if (minor == NULL)
            fatal("malloc");
        sum += sign * m[j] * det_seq(minor, n - 1);
        free(minor);
    }
    return sum;
}

typedef struct task {
    double      *mat;
    int          n;
    double       sign;   
    struct task *next;
} task_t;

static task_t         *q_head = NULL, *q_tail = NULL;
static pthread_mutex_t q_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  q_cond = PTHREAD_COND_INITIALIZER;

static long pending = 0;
static int  done    = 0;

static pthread_mutex_t sum_lock = PTHREAD_MUTEX_INITIALIZER;
static double total_sum = 0.0;

static void push_task(double *mat, int n, double sign){
    task_t *t = malloc(sizeof *t);
    if (t == NULL)
        fatal("malloc");
    t->mat = mat;
    t->n = n;
    t->sign = sign;
    t->next = NULL;

    pthread_mutex_lock(&q_lock);
    if (q_tail != NULL)
        q_tail->next = t;
    else
        q_head = t;
    q_tail = t;
    pending++;
    pthread_cond_signal(&q_cond);
    pthread_mutex_unlock(&q_lock);
}

static task_t *pop_task(void){
    task_t *t = q_head;
    if (t != NULL) {
        q_head = t->next;
        if (q_head == NULL)
            q_tail = NULL;
        t->next = NULL;
    }
    return t;
}

static void task_finished(void)
{
    pthread_mutex_lock(&q_lock);
    pending -= 1;
    if (pending == 0 && q_head == NULL) {
        done = 1;
        pthread_cond_broadcast(&q_cond);
    }
}

static void *worker(void *arg){
    int idx = (int)(intptr_t)arg;
    if (hw_ncpu > 0) {
        cpu_set_t set;
        CPU_ZERO(&set);
        CPU_SET(idx % hw_ncpu, &set);
        (void)pthread_setaffinity_np(pthread_self(), sizeof(set), &set);
    }
    pthread_setname_np(pthread_self(), "det-worker");

    pthread_mutex_lock(&q_lock);
    for (;;) {
        while (!done && q_head == NULL)
            pthread_cond_wait(&q_cond, &q_lock); 
        if (done)
            break;                    

        task_t *t = pop_task();       
        pthread_mutex_unlock(&q_lock);

        if (t->n <= SEQ_THRESHOLD) {
            /* лист */
            double r = t->sign * det_seq(t->mat, t->n);
            pthread_mutex_lock(&sum_lock);
            total_sum += r;
            pthread_mutex_unlock(&sum_lock);
            free(t->mat);
            free(t);
        } 
        else {
            double local = 0.0;
            for (int j = 0; j < t->n; j++) {
                double term = ((j & 1) ? -1.0 : 1.0) * t->mat[j];
                double *minor = build_minor(t->mat, t->n, j);
                if (minor == NULL)
                    fatal("malloc");
                if (t->n - 1 <= SEQ_THRESHOLD) {
                    local += t->sign * term * det_seq(minor, t->n - 1);
                    free(minor);
                } 
                else {
                    push_task(minor, t->n - 1, t->sign * term);
                }
            }
            pthread_mutex_lock(&sum_lock);
            total_sum += local;
            pthread_mutex_unlock(&sum_lock);
            free(t->mat);
            free(t);
        }

        task_finished();              
    }
    pthread_mutex_unlock(&q_lock);    
    return NULL;
}

static double det_pool(double *mat, int n)
{
    pthread_t *tids = malloc(sizeof(pthread_t) * (size_t)max_threads);
    if (tids == NULL)
        fatal("malloc");

    int created = 0;
    for (int i = 0; i < max_threads; i++) {
        if (pthread_create(&tids[created], NULL, worker,
                           (void *)(intptr_t)i) != 0) {
            if (created == 0) {       
                free(tids);
                double r = det_seq(mat, n);
                free(mat);
                return r;
            }
            break;
        }
        created++;
    }
    total_created = created;
    push_task(mat, n, 1.0);

    for (int i = 0; i < created; i++)
        pthread_join(tids[i], NULL);
    free(tids);

    return total_sum;
}

int main(int argc, char **argv)
{
    const char *path = NULL;
    int sequential = 0;
    int threads_given = 0;

    long ncpu_l = sysconf(_SC_NPROCESSORS_ONLN);
    hw_ncpu = (ncpu_l > 0) ? (int)ncpu_l : 1;
    max_threads = hw_ncpu;            

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-t") == 0) {
            if (i + 1 >= argc) {
                write_all(2, "usage: ./det [-s | -t N] [file]\n", 30);
                return 1;
            }
            max_threads = (int)strtol(argv[++i], NULL, 10);
            if (max_threads < 1) max_threads = 1;
            threads_given = 1;
        } else if (strcmp(argv[i], "-s") == 0) {
            sequential = 1;
        } else {
            path = argv[i];
        }
    }

    int fd = STDIN_FILENO;
    if (path != NULL) {
        fd = open(path, O_RDONLY);
        if (fd < 0) { report("open"); return 1; }
    }

    size_t len = 0;
    char *data = read_all(fd, &len);
    if (path != NULL)
        close(fd);
    if (data == NULL) {
        write_all(2, "det: read failed\n", 17);
        return 1;
    }

    char *p = data;
    double dn = strtod(p, &p);
    int n = (int)dn;
    if (n < 1 || (double)n != dn) {
        write_all(2, "det: invalid matrix size\n", 25);
        free(data);
        return 1;
    }

    double *mat = malloc(sizeof(double) * (size_t)n * (size_t)n);
    if (mat == NULL) {
        write_all(2, "det: malloc failed\n", 19);
        free(data);
        return 1;
    }
    for (long k = 0; k < (long)n * n; k++) {
        char *end;
        double v = strtod(p, &end);
        if (end == p) {
            write_all(2, "det: not enough numbers in matrix\n", 34);
            free(mat); free(data);
            return 1;
        }
        mat[k] = v;
        p = end;
    }
    free(data);

    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);

    double det;
    if (sequential) {
        det = det_seq(mat, n);
        total_created = 0;
        free(mat);
    } else {
        det = det_pool(mat, n);
        mat = NULL;                   
    }

    clock_gettime(CLOCK_MONOTONIC, &t1);
    double ms = (t1.tv_sec - t0.tv_sec) * 1000.0
              + (t1.tv_nsec - t0.tv_nsec) / 1e6;

    write_all(1, "Determinant: ", 13);
    print_double(1, det);

    write_all(1, "Size: ", 6);
    print_uint(1, (unsigned long long)n);
    write_all(1, "\n", 1);

    if (sequential) {
        write_all(1, "Mode: sequential\n", 17);
    } else {
        write_all(1, "Mode: parallel\n", 15);
        write_all(1, "Threads limit: ", 15);
        print_uint(1, (unsigned long long)max_threads);
        write_all(1, "\n", 1);
        write_all(1, "Threads created: ", 17);
        print_uint(1, (unsigned long long)total_created);
        write_all(1, "\n", 1);
        write_all(1, "Cores: ", 7);
        print_uint(1, (unsigned long long)hw_ncpu);
        write_all(1, "\n", 1);
    }

    write_all(1, "Time, ms: ", 10);
    print_double(1, ms);

    write_all(1, "PID: ", 5);
    print_uint(1, (unsigned long long)getpid());
    write_all(1, " (threads: ps -T -p <PID> | top -H -p <PID>)\n", 45);

    (void)threads_given;
    return 0;
}