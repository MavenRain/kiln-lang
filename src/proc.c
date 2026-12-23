/* Direct execution. A private close-on-exec pipe distinguishes a
   failure before exec from a program that itself returns 127. */
#define _GNU_SOURCE
#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "proc.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "confine.h"

static uint64_t millis(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t))
        return 0;
    return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void release(int *fd)
{
    if (*fd >= 0)
        close(*fd);
    *fd = -1;
}

static void spawn_failed(int fd)
{
    int e = errno;
    ssize_t n = write(fd, &e, sizeof(e));
    (void)n;
    _exit(127);
}

/* Until exec, a bare EOF on the status pipe would turn a cancelled
   setup into a start. The pipe is open on 3 while this handler is
   active. A successful exec closes it and resets the handler. */
static void setup_cancelled(int sig)
{
    (void)sig;
    errno = EINTR;
    spawn_failed(3);
}

static void child(const ProcSpec *spec, int out[3], int null, long limit)
{
    int i;
    struct sigaction normal = {0};
    sigset_t mask;
    normal.sa_handler = SIG_DFL;
    sigemptyset(&normal.sa_mask);
    sigemptyset(&mask);
    if (setpgid(0, 0) || sigaction(SIGINT, &normal, NULL) ||
        sigaction(SIGPIPE, &normal, NULL) || chdir(spec->cwd) ||
        dup2(null, 0) < 0 || dup2(out[0], 1) < 0 || dup2(out[1], 2) < 0 ||
        dup2(out[2], 3) < 0)
        spawn_failed(out[2]);
    normal.sa_handler = setup_cancelled;
    if (fcntl(3, F_SETFD, FD_CLOEXEC) || sigaction(SIGTERM, &normal, NULL) ||
        sigprocmask(SIG_SETMASK, &mask, NULL))
        spawn_failed(3);
#if defined(__linux__) && defined(SYS_close_range)
    if (syscall(SYS_close_range, 4, ~0u, 0))
#endif
        for (i = 4; i < limit; ++i)
            close(i);
    if (!confine(spec))
        spawn_failed(3);
    execve(spec->path, spec->argv, spec->env);
    spawn_failed(3);
}

static int above_stdio(int fd)
{
    if (fd >= 0 && fd < 4) {
        int new_fd = fcntl(fd, F_DUPFD, 4);
        close(fd);
        return new_fd;
    }
    return fd;
}

void proc_start(Proc *p, const ProcSpec *spec)
{
    int w[3] = {-1, -1, -1}, i, null = -1;
    sigset_t block, original;
    long limit = sysconf(_SC_OPEN_MAX);
    uint64_t now = millis();
    memset(p, 0, sizeof(*p));
    p->result.tag = PROC_FAULT;
    p->result.detail = FS_IO;
    for (i = 0; i < 3; ++i)
        p->fd[i] = -1;
    if (!now || limit < 4 || limit > 1048576 || !spec->seconds ||
        spec->seconds > ACT_BYTES || spec->cap[0] > ACT_BYTES || spec->cap[1] > ACT_BYTES)
        return;
    p->deadline = now + 1000u * spec->seconds;
    p->cap[0] = spec->cap[0];
    p->cap[1] = spec->cap[1];
    null = above_stdio(open("/dev/null", O_RDONLY | O_CLOEXEC));
    if (null < 0)
        goto failed;
    for (i = 0; i < 3; ++i) {
        int pair[2];
        if (pipe(pair))
            goto failed;
        p->fd[i] = above_stdio(pair[0]);
        w[i] = above_stdio(pair[1]);
        if (p->fd[i] < 0 || w[i] < 0 || fcntl(p->fd[i], F_SETFL, O_NONBLOCK) ||
            fcntl(p->fd[i], F_SETFD, FD_CLOEXEC) || fcntl(w[i], F_SETFD, FD_CLOEXEC))
            goto failed;
    }
    /* Keep the group stop pending in the child until fd 3 and its
       setup handler are ready. Leave the parent's SIGINT live. */
    sigemptyset(&block);
    sigaddset(&block, SIGTERM);
    if (sigprocmask(SIG_BLOCK, &block, &original))
        goto failed;
    /* Opening the pipes can itself take a signal. Do the last
       cancellation check at admission to fork. */
    if (spec->stop && *spec->stop) {
        sigprocmask(SIG_SETMASK, &original, NULL);
        p->interrupted = 1;
        errno = EINTR;
        goto failed;
    }
    p->pid = fork();
    if (!p->pid)
        child(spec, w, null, limit);
    sigprocmask(SIG_SETMASK, &original, NULL);
    if (p->pid < 0)
        goto failed;
    /* Also set the group here so a cancellation can race with exec. */
    setpgid(p->pid, p->pid);
    for (i = 0; i < 3; ++i)
        release(&w[i]);
    close(null);
    return;
failed:
    p->result.detail = fs_error(errno);
    p->pid = 0;
    for (i = 0; i < 3; ++i) {
        release(&p->fd[i]);
        release(&w[i]);
    }
    release(&null);
}

static void terminate(Proc *p, ProcTag tag, unsigned detail)
{
    int i, status;
    pid_t rc;
    if (p->pid > 0) {
        kill(-p->pid, SIGKILL);
        kill(p->pid, SIGKILL);
        do {
            rc = waitpid(p->pid, &status, 0);
        } while (rc < 0 && errno == EINTR);
        p->pid = 0;
    }
    for (i = 0; i < 3; ++i)
        release(&p->fd[i]);
    if (tag == PROC_OVER || tag == PROC_FAULT) {
        p->result.out.count = 0;
        p->result.err.count = 0;
    }
    p->result.tag = tag;
    p->result.detail = detail;
}

/* Read one bounded part from each pipe before looking at the clock
   again. Never let a busy stream keep the other one from draining. */
static void receive(Proc *p, int which)
{
    int e = 0;
    ProcStream *s = which ? &p->result.err : &p->result.out;
    unsigned char extra;
    unsigned left = which == 2 ? 0 : p->cap[which] - s->count;
    void *dst = left ? s->bytes + s->count : &extra;
    ssize_t n;
    if (p->fd[which] < 0)
        return;
    if (which == 2)
        n = read(p->fd[which], &e, sizeof(e));
    else
        n = read(p->fd[which], dst, left ? left : 1);
    if (n < 0) {
        if (errno != EAGAIN && errno != EINTR && errno != EWOULDBLOCK)
            terminate(p, PROC_FAULT, FS_IO);
    } else if (!n) {
        if (which == 2)
            p->started = 1;
        release(&p->fd[which]);
    } else if (which == 2) {
        terminate(p, PROC_FAULT, n == sizeof(e) ? fs_error(e) : FS_IO);
    } else if (!left) {
        p->started = 1;
        terminate(p, PROC_OVER, which);
    } else {
        p->started = 1;
        s->count += (unsigned)n;
    }
}

/* Take all that the pipes hold now. Each turn takes a byte or an EOF,
   so the caps bound the number of turns. */
static void drain(Proc *p)
{
    unsigned count;
    int open;
    do {
        count = p->result.out.count + p->result.err.count;
        open = (p->fd[0] >= 0) + (p->fd[1] >= 0) + (p->fd[2] >= 0);
        receive(p, 2);
        receive(p, 0);
        receive(p, 1);
    } while (p->pid && (count != p->result.out.count + p->result.err.count ||
             open != (p->fd[0] >= 0) + (p->fd[1] >= 0) + (p->fd[2] >= 0)));
}

static void finish_ready(Proc *p)
{
    int status, seen = 0;
    siginfo_t info = {0};
    pid_t rc;
    if (!p->pid)
        return;
    /* A helper can close both streams and keep running. Keep the
       leader's pid reserved until we stop the rest of its group. */
    if (!p->ended) {
        do {
            seen = waitid(P_PID, p->pid, &info, WEXITED | WNOHANG | WNOWAIT);
        } while (seen && errno == EINTR);
    }
    if (seen) {
        if (errno == ECHILD)
            p->pid = 0;
        terminate(p, PROC_FAULT, FS_IO);
        return;
    }
    if (!p->ended && !info.si_pid)
        return;
    if (!p->ended && kill(-p->pid, SIGKILL) && errno != ESRCH) {
#ifdef __APPLE__
        /* With only the zombie leader, Darwin can return EPERM.
           Members must keep the runner's user and process group. */
        if (errno != EPERM)
#endif
        {
            terminate(p, PROC_FAULT, FS_IO);
            return;
        }
    }
    /* A helper can also keep a pipe open. Stop it before waiting for
       EOF. Drain all data written before the group stopped. */
    p->ended = 1;
    if (p->fd[0] >= 0 || p->fd[1] >= 0 || p->fd[2] >= 0)
        return;
    do {
        rc = waitpid(p->pid, &status, 0);
    } while (rc < 0 && errno == EINTR);
    if (rc > 0) {
        p->pid = 0;
        if (WIFEXITED(status)) {
            p->result.tag = PROC_EXIT;
            p->result.detail = WEXITSTATUS(status);
        } else if (WIFSIGNALED(status)) {
            p->result.tag = PROC_SIGNAL;
            p->result.detail = WTERMSIG(status);
        }
    } else {
        p->pid = 0;
        p->result.tag = PROC_FAULT;
        p->result.detail = FS_IO;
    }
}

/* The least time to empty the pipes after the end of a leader. */
enum { DRAIN_MS = 1000 };

/* Service each leader once. Return on transitions before sleeping.
   A file copy can also request one pass with no wait. */
int proc_service(Proc **batch, unsigned n, volatile sig_atomic_t *stop, int wait)
{
    struct pollfd fds[3 * BUILD_SLOTS];
    unsigned i, active = 0, used = 0;
    uint64_t now = millis();
    int delay = 10;
    if (n > BUILD_SLOTS)
        return 0;
    for (i = 0; i < n; ++i) {
        Proc *p = batch[i];
        unsigned before = used, j;
        int started = p->started, ended = p->ended;
        if (!p->pid)
            continue;
        receive(p, 2);
        receive(p, 0);
        receive(p, 1);
        if (p->pid && !now)
            terminate(p, PROC_FAULT, FS_IO);
        if (p->pid && *stop && !p->interrupted) {
            p->interrupted = 1;
            p->deadline = now + 100;
            if (kill(-p->pid, SIGTERM) && errno == ESRCH)
                kill(p->pid, SIGTERM);
        }
        if (p->pid && p->interrupted && now >= p->deadline)
            terminate(p, PROC_SIGNAL, SIGKILL);
        finish_ready(p);
        /* The limit is for a leader at work. This look can be late, so
           test the limit after the end. A leader that has ended gets a
           bounded time for its pipes: a helper that left the group can
           hold them open. */
        if (p->pid && !p->interrupted) {
            if (p->ended && !ended && p->deadline < now + DRAIN_MS)
                p->deadline = now + DRAIN_MS;
            if (now >= p->deadline && p->ended) {
                drain(p);
                finish_ready(p);
            }
            if (p->pid && now >= p->deadline)
                terminate(p, PROC_TIMEOUT, 0);
        }
        if (!p->pid || started != p->started || ended != p->ended)
            wait = 0;
        if (!p->pid)
            continue;
        ++active;
        if (p->deadline - now < (unsigned)delay)
            delay = (int)(p->deadline - now);
        for (j = 0; j < 3; ++j) {
            if (p->fd[j] >= 0) {
                fds[used].fd = p->fd[j];
                fds[used].events = POLLIN;
                fds[used++].revents = 0;
            }
        }
        if (used == before && delay > 1)
            delay = 1;
    }
    if (wait && active && poll(fds, used, delay) < 0 && errno != EINTR) {
        for (i = 0; i < n; ++i)
            if (batch[i]->pid)
                terminate(batch[i], PROC_FAULT, FS_IO);
        return 0;
    }
    return active != 0;
}

void proc_collect(Proc **batch, unsigned n, volatile sig_atomic_t *stop)
{
    while (proc_service(batch, n, stop, 1))
        ;
}

void proc_finish(Proc *p, volatile sig_atomic_t *stop)
{
    proc_collect(&p, 1, stop);
}
