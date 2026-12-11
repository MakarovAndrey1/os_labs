#define _GNU_SOURCE
#include <stdlib.h>
#include <stddef.h>
#include <stdint.h>     
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <signal.h>
#include <semaphore.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>

#define FILE_NAME_LEN  256  
#define NAME_LEN       128  
#define WAIT_TIMEOUT_SEC 60 
#define RESULTS_MARGIN 256  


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

static int put_hex(char *dst, int pos, unsigned long v)
{
    char tmp[20];
    int n = 0;
    do {
        int d = (int)(v & 15);
        tmp[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
        v >>= 4;
    } while (v > 0);
    while (n > 0)
        dst[pos++] = tmp[--n];
    return pos;
}

static int make_name(char *dst, size_t cap, const char *kind,
                     unsigned long attempt)
{
    unsigned long tag = (unsigned long)getpid() * 1000003UL
                      ^ (unsigned long)time(NULL);
    int pos = put_str(dst, 0, "/lab2_");
    pos = put_str(dst, pos, kind);
    dst[pos++] = '_';
    pos = put_hex(dst, pos, tag);
    dst[pos++] = '_';
    char tmp[24];
    int n = 0;
    do {
        tmp[n++] = (char)('0' + attempt % 10);
        attempt /= 10;
    } while (attempt > 0);
    while (n > 0)
        dst[pos++] = tmp[--n];
    dst[pos] = '\0';
    if ((size_t)pos >= cap)
        return -1;
    return 0;
}

static int open_unique_shm(char *name, size_t cap, int *out_fd)
{
    for (unsigned long attempt = 0; attempt < 100; attempt++) {
        if (make_name(name, cap, "shm", attempt) < 0)
            return -1;
        int fd = shm_open(name, O_CREAT | O_EXCL | O_RDWR, 0600);
        if (fd >= 0) {
            *out_fd = fd;
            return 0;
        }
        if (errno != EEXIST)
            return -1;   
    }
    return -1;
}

static sem_t *open_unique_sem(char *name, size_t cap, const char *kind,
                              unsigned int value)
{
    for (unsigned long attempt = 0; attempt < 100; attempt++) {
        if (make_name(name, cap, kind, attempt) < 0)
            return SEM_FAILED;
        sem_t *s = sem_open(name, O_CREAT | O_EXCL, 0600, value);
        if (s != SEM_FAILED)
            return s;
        if (errno != EEXIST)
            return SEM_FAILED;
    }
    return SEM_FAILED;
}

int main(void)
{

    char filename[FILE_NAME_LEN];
    size_t flen = 0;
    while (flen < FILE_NAME_LEN - 1) {
        char c;
        ssize_t n = read(STDIN_FILENO, &c, 1);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            write_all(2, "parent: read error\n", 19);
            return 1;
        }
        if (n == 0)          
            break;
        if (c == '\n')       
            break;
        filename[flen++] = c;
    }
    filename[flen] = '\0';
    if (flen == 0) {
        write_all(2, "parent: empty filename\n", 23);
        return 1;
    }

    int fd = open(filename, O_RDONLY);
    if (fd < 0) {
        report("parent: open");
        return 1;
    }

    struct stat st;
    if (fstat(fd, &st) < 0) {
        report("parent: fstat");
        close(fd);
        return 1;
    }
    if (st.st_size < 0) {
        close(fd);
        return 1;
    }
    size_t data_size = (size_t)st.st_size;

    char shm_name[NAME_LEN], sem_data_name[NAME_LEN], sem_done_name[NAME_LEN];

    int shm_fd;
    if (open_unique_shm(shm_name, sizeof shm_name, &shm_fd) < 0) {
        report("parent: shm_open");
        close(fd);
        return 1;
    }

    sem_t *sem_data = open_unique_sem(sem_data_name, sizeof sem_data_name,
                                      "sem_data", 0);
    sem_t *sem_done = open_unique_sem(sem_done_name, sizeof sem_done_name,
                                      "sem_done", 0);
    if (sem_data == SEM_FAILED || sem_done == SEM_FAILED) {
        report("parent: sem_open");
        if (sem_data != SEM_FAILED) {      
            sem_close(sem_data);
            sem_unlink(sem_data_name);
        }
        close(shm_fd);
        shm_unlink(shm_name);
        close(fd);
        return 1;
    }

    if (data_size > (SIZE_MAX - sizeof(struct shm_header) - RESULTS_MARGIN) / 16) {
        write_all(2, "parent: file too large\n", 23);
        sem_close(sem_data);
        sem_close(sem_done);
        sem_unlink(sem_data_name);
        sem_unlink(sem_done_name);
        close(shm_fd);
        shm_unlink(shm_name);
        close(fd);
        return 1;
    }
    size_t results_cap = data_size * 16 + RESULTS_MARGIN;
    size_t total = sizeof(struct shm_header) + data_size + results_cap;

    if (ftruncate(shm_fd, (off_t)total) < 0) {
        report("parent: ftruncate");
        sem_close(sem_data);
        sem_close(sem_done);
        sem_unlink(sem_data_name);
        sem_unlink(sem_done_name);
        close(shm_fd);
        shm_unlink(shm_name);
        close(fd);
        return 1;
    }

    void *shm = mmap(NULL, total, PROT_READ | PROT_WRITE, MAP_SHARED,
                     shm_fd, 0);
    if (shm == MAP_FAILED) {
        report("parent: mmap");
        sem_close(sem_data);
        sem_close(sem_done);
        sem_unlink(sem_data_name);
        sem_unlink(sem_done_name);
        close(shm_fd);
        shm_unlink(shm_name);
        close(fd);
        return 1;
    }

    struct shm_header *hdr = (struct shm_header *)shm;
    char *data_area   = (char *)shm + sizeof(*hdr);
    char *result_area = data_area + data_size;

    size_t got = 0;
    while (got < data_size) {
        ssize_t r = read(fd, data_area + got, data_size - got);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            report("parent: read file");
            munmap(shm, total);
            sem_close(sem_data);
            sem_close(sem_done);
            sem_unlink(sem_data_name);
            sem_unlink(sem_done_name);
            close(shm_fd);
            shm_unlink(shm_name);
            close(fd);
            return 1;
        }
        if (r == 0)  
            break;
        got += (size_t)r;
    }
    close(fd);

    hdr->data_len = got;      
    hdr->results_len = 0;

    while (sem_post(sem_data) < 0) {
        if (errno == EINTR)
            continue;
        report("parent: sem_post");
        munmap(shm, total);
        sem_close(sem_data);
        sem_close(sem_done);
        sem_unlink(sem_data_name);
        sem_unlink(sem_done_name);
        close(shm_fd);
        shm_unlink(shm_name);
        return 1;
    }

    pid_t pid = fork();
    if (pid < 0) {
        report("parent: fork");
        munmap(shm, total);
        sem_close(sem_data);
        sem_close(sem_done);
        sem_unlink(sem_data_name);
        sem_unlink(sem_done_name);
        close(shm_fd);
        shm_unlink(shm_name);
        return 1;
    }

    if (pid == 0) {
        char *cargv[] = { "child", shm_name, sem_data_name,
                          sem_done_name, NULL };
        char *cenvp[] = { NULL };
        execve("./child", cargv, cenvp);
        report("parent: execve");
        _exit(127);   
    }

    int got_done = 0;
    int child_status = 0;
    time_t deadline = time(NULL) + WAIT_TIMEOUT_SEC;
    for (;;) {
        if (sem_trywait(sem_done) == 0) {
            got_done = 1;
            break;
        }
        if (errno != EAGAIN) {
            report("parent: sem_trywait");
            break;
        }
        pid_t r = waitpid(pid, &child_status, WNOHANG);
        if (r == pid) {
            if (WIFEXITED(child_status) && WEXITSTATUS(child_status) == 0)
                write_all(2, "parent: child finished without sem_done\n", 39);
            else
                write_all(2, "parent: child failed (see messages above)\n", 42);
            break;
        }
        if (r < 0) {
            report("parent: waitpid");
            break;
        }
        if (time(NULL) >= deadline) {
            write_all(2, "parent: timeout waiting for child\n", 34);
            kill(pid, SIGTERM);
            (void)waitpid(pid, &child_status, 0);
            break;
        }
        usleep(20000);   
    }

    int rc = 1;
    if (got_done) {
        if (hdr->results_len <= results_cap) {
            write_all(STDOUT_FILENO, result_area, hdr->results_len);
            rc = 0;
        } else {
            write_all(2, "parent: corrupt results in shm\n", 31);
        }
        if (waitpid(pid, &child_status, 0) < 0 && errno != ECHILD) {
            report("parent: waitpid");
            rc = 1;
        }
    } else {
        (void)kill(pid, SIGTERM);      
        (void)waitpid(pid, &child_status, 0);
    }

    munmap(shm, total);
    close(shm_fd);
    sem_close(sem_data);
    sem_close(sem_done);
    sem_unlink(sem_data_name);
    sem_unlink(sem_done_name);
    shm_unlink(shm_name);
    return rc;
}
