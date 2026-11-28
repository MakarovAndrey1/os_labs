#include <stdlib.h>   
#include <stddef.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/wait.h>

#define NAME_MAX_LEN 256
#define BUF_SIZE 4096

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

int main(void)
{
    char filename[NAME_MAX_LEN];
    size_t flen = 0;

    while (flen < NAME_MAX_LEN - 1) {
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

    int pipefd[2];
    if (pipe(pipefd) < 0) {
        report("parent: pipe");
        close(fd);
        return 1;
    }

    pid_t pid = fork();
    if (pid < 0) {
        report("parent: fork");
        close(fd);
        close(pipefd[0]);
        close(pipefd[1]);
        return 1;
    }

    if (pid == 0) {

        if (dup2(fd, STDIN_FILENO) < 0) {
            report("child: dup2 stdin");
            _exit(1);
        }
        if (dup2(pipefd[1], STDOUT_FILENO) < 0) {
            report("child: dup2 stdout");
            _exit(1);
        }

        close(fd);
        close(pipefd[0]);
        close(pipefd[1]);

        char *argv[] = { "child", NULL };
        char *envp[] = { NULL };
        execve("./child", argv, envp);

        report("child: execve");
        _exit(127);
    }

    close(fd);
    close(pipefd[1]);  

    char buf[BUF_SIZE];
    for (;;) {
        ssize_t n = read(pipefd[0], buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            report("parent: read from pipe");
            break;
        }
        if (n == 0)
            break;               
        write_all(STDOUT_FILENO, buf, (size_t)n);
    }
    close(pipefd[0]);

    int status;
    if (waitpid(pid, &status, 0) < 0) {
        report("parent: waitpid");
        return 1;
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) != 0) {
        write_all(2, "parent: child exited with error\n", 32);
        return 1;
    }
    if (WIFSIGNALED(status)) {
        write_all(2, "parent: child killed by signal\n", 31);
        return 1;
    }
    return 0;
}
