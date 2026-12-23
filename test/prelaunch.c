/* Inject SIGINT before fork, in the new child or just before exec.
   No case starts the tool. The last two own a child. */
#define _GNU_SOURCE
#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <signal.h>
#include <unistd.h>

#if defined(S7_AT_EXEC) || defined(S7_AT_FORK)
static pid_t owner;

static pid_t marked_fork(void)
{
    pid_t pid;
    owner = getpid();
    pid = fork();
#ifdef S7_AT_FORK
    if (!pid && getppid() == owner && !kill(owner, SIGINT)) {
        sigset_t pending;
        unsigned i;
        for (i = 0; i < 80; ++i) {
            if (!sigpending(&pending) && sigismember(&pending, SIGTERM) == 1)
                break;
            usleep(1000);
        }
    }
#endif
    return pid;
}

#define fork marked_fork
#ifdef S7_AT_EXEC
static int marked_exec(const char *path, char *const argv[], char *const env[])
{
    (void)path;
    (void)argv;
    (void)env;
    if (owner > 1 && getppid() == owner && !kill(owner, SIGINT))
        pause();
    return -1;
}

#define execve marked_exec
#endif
#else
static int marked_pipe(int fd[2])
{
    static unsigned pairs;
    int status = pipe(fd);
    if (!status && ++pairs == 3)
        raise(SIGINT);
    return status;
}

#define pipe marked_pipe
#endif
#include "../src/proc.c"
