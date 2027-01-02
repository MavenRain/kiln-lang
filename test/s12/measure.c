/* Peak memory, wall time and CPU time of ONE child.
     measure LIMIT_SECONDS CMD [ARG]...
   The one line on standard output:
     WALL_MS USER_MS SYSTEM_MS PEAK_BYTES exit CODE
     WALL_MS USER_MS SYSTEM_MS PEAK_BYTES signal NUMBER
   The times are whole milliseconds, rounded down. The numbers are those of
   wait4: the child and each descendant that the child waited for. The times are
   sums. The peak is the largest one of a single process, not a sum. On Linux the
   peak also has the pages of this program from before exec, so it stays small.
   Exit: 0 with a line, 2 without one. The standard output of the child goes to
   standard error. When this program is killed, its child is killed too. */
#define _DEFAULT_SOURCE 1
#include "measure.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ru_maxrss has bytes on macOS and kilobytes on Linux. */
#ifdef __APPLE__
enum { PEAK_UNIT = 1 };
#else
enum { PEAK_UNIT = 1024 };
#endif

static long long milliseconds(const struct timeval *t)
{
    return (long long)t->tv_sec*1000 + t->tv_usec/1000;
}

static long long between(const struct timespec *a, const struct timespec *b)
{
    return ((long long)(b->tv_sec - a->tv_sec)*1000000000 + (b->tv_nsec - a->tv_nsec))/1000000;
}

/* Only the parent keeps LIFE open after exec. Its death, even by SIGKILL,
   wakes either poll. The child cannot cancel a timer in the guard. */
static void watch(int life, unsigned limit)
{
    struct pollfd p = {life, POLLIN, 0};
    pid_t child;
    if (read(life, &child, sizeof(child)) == (ssize_t)sizeof(child)) {
        if (!poll(&p, 1, (int)limit * 1000)) {
            kill(child, SIGALRM);
            /* Give the default signal time to act. An ignored or blocked
               alarm must not leave the parent waiting forever. */
            poll(&p, 1, 1000);
        }
        kill(child, SIGKILL);
    }
    _exit(0);
}

/* The guard ends as it does when this program ends. Its signal changes nothing: the
   child has ended, and it keeps its number until wait4. */
static void dismiss(pid_t guard, int life)
{
    close(life);
    while (waitpid(guard, NULL, 0) < 0 && errno == EINTR)
        continue;
}

/* The child gives the guard its number before exec. REPORT and LIFE close
   at exec. A failed start writes its errno to REPORT. */
static void become(char **argv, int report, int life)
{
    const pid_t child = getpid();
    sigset_t none;
    int fault;
    sigemptyset(&none);
    if (signal(SIGALRM, SIG_DFL) != SIG_ERR && !sigprocmask(SIG_SETMASK, &none, NULL) &&
        !fcntl(report, F_SETFD, FD_CLOEXEC) && !fcntl(life, F_SETFD, FD_CLOEXEC) &&
        write(life, &child, sizeof(child)) == (ssize_t)sizeof(child) && dup2(2, 1) == 1) {
        execv(argv[0], argv);
    }
    fault = errno;
    _exit(write(report, &fault, sizeof(fault)) == (ssize_t)sizeof(fault) ? 127 : 126);
}

int measure_child(char **argv, unsigned limit, Measure *out)
{
    struct timespec from, to;
    struct rusage use;
    siginfo_t info;
    int life[2], report[2], status, fault, ended;
    ssize_t n;
    pid_t guard, pid;
    if (!limit || limit > 43200 || pipe(life))
        return 0;
    guard = fork();
    if (!guard) {
        close(life[1]);
        watch(life[0], limit);
    }
    close(life[0]);
    if (guard < 0) {
        close(life[1]);
        return 0;
    }
    /* A signal to the group of this program must not end the guard. */
    if (setpgid(guard, guard) || pipe(report)) {
        dismiss(guard, life[1]);
        return 0;
    }
    clock_gettime(CLOCK_MONOTONIC, &from);
    pid = fork();
    if (!pid) {
        close(report[0]);
        become(argv, report[1], life[1]);
    }
    close(report[1]);
    if (pid < 0) {
        close(report[0]);
        dismiss(guard, life[1]);
        return 0;
    }
    n = read(report[0], &fault, sizeof(fault));
    do
        ended = waitid(P_PID, (id_t)pid, &info, WEXITED | WNOWAIT);
    while (ended < 0 && errno == EINTR);
    clock_gettime(CLOCK_MONOTONIC, &to);
    close(report[0]);
    dismiss(guard, life[1]);
    if (wait4(pid, &status, 0, &use) != pid || ended || n)
        return 0;
    out->wall_ms = between(&from, &to);
    out->user_ms = milliseconds(&use.ru_utime);
    out->system_ms = milliseconds(&use.ru_stime);
    out->peak_bytes = (long long)use.ru_maxrss*PEAK_UNIT;
    out->end = WIFSIGNALED(status) ? MEASURE_SIGNAL : MEASURE_EXIT;
    out->code = WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status);
    return 1;
}

#ifndef MEASURE_TEST
/* A lock on the program file SELF. It closes at exec, so the child does not have it.
   The guard has it until it has killed the child. */
static int alone(const char *self)
{
    int fd = open(self, O_RDONLY | O_CLOEXEC);
    return fd >= 0 && !flock(fd, LOCK_EX | LOCK_NB);
}

int main(int argc, char **argv)
{
    Measure m;
    char *end = NULL;
    unsigned long limit = argc > 2 ? strtoul(argv[1], &end, 10) : 0;
    if (argc < 3 || !end || *end || !limit || limit > 43200) {
        fprintf(stderr, "usage: measure LIMIT_SECONDS CMD [ARG]...\n");
        return 2;
    }
    if (!alone(argv[0])) {
        fprintf(stderr, "measure: an earlier run is not finished\n");
        return 2;
    }
    if (!measure_child(argv + 2, (unsigned)limit, &m)) {
        fprintf(stderr, "measure: %s did not start\n", argv[2]);
        return 2;
    }
    printf("%lld %lld %lld %lld %s %d\n", m.wall_ms, m.user_ms, m.system_ms, m.peak_bytes,
           m.end == MEASURE_SIGNAL ? "signal" : "exit", m.code);
    return fflush(stdout) || ferror(stdout) ? 2 : 0;
}
#endif
