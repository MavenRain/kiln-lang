#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include "../src/proc.h"
#include "files.h"

#include <sys/file.h>
#include <sys/wait.h>
#include <time.h>

static Proc process;
static ProcSpec spec;
static volatile sig_atomic_t stop;
static char path[4096], home[4096];
static unsigned cases;

static void run_case(char *mode, unsigned out, unsigned err, ProcTag expected,
                     unsigned detail, unsigned a, unsigned b)
{
    pid_t child;
    unsigned i;
    ProcResult *r = &process.result;
    spec.argv[2] = mode;
    spec.cap[0] = out;
    spec.cap[1] = err;
    proc_start(&process, &spec);
    child = process.pid;
    proc_finish(&process, &stop);
    NEED(r->tag == expected);
    NEED(r->detail == detail && r->out.count == a && r->err.count == b);
    for (i = 0; i < a; ++i)
        NEED(r->out.bytes[i] == 'x');
    for (i = 0; i < b; ++i)
        NEED(r->err.bytes[i] == 'y');
    NEED(!process.pid && process.fd[0] < 0 && process.fd[1] < 0 && process.fd[2] < 0);
    if (child > 0)
        NEED(waitpid(child, NULL, WNOHANG) < 0 && errno == ECHILD);
    NEED(process.started == (expected != PROC_FAULT));
    ++cases;
}

/* The process leader has exited. No member in the same group may
   keep the lease, even if it closed all the runner's pipes. */
static void member_gone(int root)
{
    struct timespec delay = {0, 10000000};
    int fd = openat(root, "here", O_RDONLY);
    unsigned i;
    NEED(fd >= 0);
    for (i = 0; i < 50; ++i) {
        if (!flock(fd, LOCK_EX | LOCK_NB))
            break;
        NEED(errno == EWOULDBLOCK);
        nanosleep(&delay, NULL);
    }
    NEED(i < 50);
    NEED(!close(fd));
}

/* This program is also a tool: a leader that ends while its helper has
   both pipes open. The helper of "held" stays in the group. The others
   leave it. The helper of "later" writes after the leader has ended. */
static int holder(const char *mode)
{
    int ready[2], later = !strcmp(mode, "later");
    char byte = 0;
    pid_t child;
    if (pipe(ready) || (child = fork()) < 0)
        return 90;
    if (!child) {
        if (strcmp(mode, "held") && setsid() < 0)
            _exit(90);
        if (write(ready[1], &byte, 1) != 1)
            _exit(90);
        sleep(later ? 2 : 8);
        _exit(later && (write(1, "xxx", 3) != 3 || write(2, "yyyy", 4) != 4));
    }
    close(ready[1]);
    if (read(ready[0], &byte, 1) != 1)
        return 90;
    return !later && (write(1, "xxx", 3) != 3 || write(2, "yyyy", 4) != 4);
}

enum { L_GROUP, L_EMPTY, L_CODE, L_SIGNAL, L_OVER, L_HELD, L_LATER, L_ESCAPE,
       L_STOP_CODE, L_STOP_TERM, L_STOP_KILL, LATE };
static Proc late[LATE];
static char self[4096];
static unsigned wrong;

static unsigned long long clock_ms(void)
{
    struct timespec now;
    NEED(!clock_gettime(CLOCK_MONOTONIC, &now));
    return (unsigned long long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static void late_start(unsigned i, char *mode, unsigned out, unsigned err)
{
    spec.argv[2] = mode;
    spec.cap[0] = out;
    spec.cap[1] = err;
    proc_start(&late[i], &spec);
    NEED(late[i].pid > 0);
}

/* Show each wrong result, not only the first one. */
static void late_end(unsigned i, const char *name, ProcTag tag, unsigned detail,
                     unsigned a, unsigned b)
{
    Proc *p = &late[i];
    const ProcResult *r = &p->result;
    proc_finish(p, &stop);
    if (r->tag == tag && r->detail == detail && r->out.count == a && r->err.count == b &&
        !memcmp(r->out.bytes, "xxx", a) && !memcmp(r->err.bytes, "yyyy", b) &&
        !p->pid && p->fd[0] < 0 && p->fd[1] < 0 && p->fd[2] < 0)
        return;
    ++wrong;
    printf("late service, %s: tag %d, detail %u, streams %u and %u\n",
           name, (int)r->tag, r->detail, r->out.count, r->err.count);
}

static void look(unsigned i, long ms)
{
    struct timespec pause = {ms / 1000, ms % 1000 * 1000000};
    Proc *p = &late[i];
    proc_service(&p, 1, &stop, 0);
    NEED(!nanosleep(&pause, NULL));
}

/* The runner does not look at these actions until their limit has passed. */
static void late_service(int root)
{
    static const unsigned ended[] = {L_EMPTY, L_CODE, L_SIGNAL, L_OVER, L_HELD,
                                     L_LATER, L_ESCAPE, L_STOP_CODE};
    struct timespec pause = {1, 300000000};
    unsigned long long start;
    unsigned i;
    siginfo_t info;
    spec.seconds = 1;
    spec.env[0] = NULL;
    late_start(L_EMPTY, "empty", 0, 0);
    spec.env[0] = "EMPTY=";
    late_start(L_GROUP, "groupTimeout", 3, 4);
    late_start(L_CODE, "code", 3, 4);
    late_start(L_SIGNAL, "signal", 3, 4);
    late_start(L_OVER, "ok", 2, 4);
    late_start(L_STOP_CODE, "code", 3, 4);
    late_start(L_STOP_TERM, "timeout", 3, 4);
    late_start(L_STOP_KILL, "timeout", 3, 4);
    spec.path = self;
    late_start(L_HELD, "held", 3, 4);
    late_start(L_LATER, "later", 3, 4);
    late_start(L_ESCAPE, "escape", 3, 4);
    NEED(!nanosleep(&pause, NULL));
    for (i = 0; i < sizeof(ended) / sizeof(*ended); ++i)
        NEED(!waitid(P_PID, late[ended[i]].pid, &info, WEXITED | WNOWAIT));
    late_end(L_GROUP, "at work at the limit", PROC_TIMEOUT, 0, 3, 4);
    member_gone(root);
    late_end(L_EMPTY, "ended, no output", PROC_EXIT, 0, 0, 0);
    late_end(L_CODE, "ended, output", PROC_EXIT, 37, 3, 4);
    late_end(L_SIGNAL, "ended by a signal", PROC_SIGNAL, SIGTERM, 3, 4);
    late_end(L_OVER, "too much output", PROC_OVER, 0, 0, 0);
    late_end(L_HELD, "helper in the group", PROC_EXIT, 0, 3, 4);
    /* The second look is late too. The bytes and the EOF are there. */
    look(L_LATER, 1500);
    late_end(L_LATER, "bytes after the end", PROC_EXIT, 0, 3, 4);
    /* No EOF comes from a helper that has left the group. */
    start = clock_ms();
    late_end(L_ESCAPE, "helper not in the group", PROC_TIMEOUT, 0, 3, 4);
    NEED(clock_ms() - start < 3000);
    /* After SIGINT the 100 ms period decides, as before. */
    stop = 1;
    late_end(L_STOP_CODE, "SIGINT, ended", PROC_EXIT, 37, 3, 4);
    late_end(L_STOP_TERM, "SIGINT, at work", PROC_SIGNAL, SIGTERM, 3, 4);
    look(L_STOP_KILL, 300);
    late_end(L_STOP_KILL, "SIGINT, second look late", PROC_SIGNAL, SIGKILL, 3, 4);
    stop = 0;
    /* The same helper, with a runner that is not late. */
    start = clock_ms();
    late_start(L_ESCAPE, "escape", 3, 4);
    late_end(L_ESCAPE, "helper not in the group, no delay", PROC_TIMEOUT, 0, 3, 4);
    NEED(clock_ms() - start >= 1000 && clock_ms() - start < 5000);
    spec.path = path;
    NEED(!wrong);
    puts("s10 late service: ok (8 looks after the limit, 3 after SIGINT, bounded drain)");
}

int main(int argc, char **argv)
{
    int root;
    if (argc == 3 && !strcmp(argv[1], "process"))
        return holder(argv[2]);
    NEED(argc == 2 && realpath(argv[0], self));
    root = test_tree(argv[1]);
    put_bytes(root, "here", "", 0);
    NEED(realpath("build/test-tool", path) && realpath(workspace, home));
    spec.path = path;
    spec.cwd = spec.inputs = spec.outputs = home;
    spec.argv[0] = "/tools/probe";
    spec.argv[1] = "process";
    spec.seconds = 1;
    run_case("empty", 0, 0, PROC_EXIT, 0, 0, 0);
    spec.env[0] = "EMPTY=";
    spec.env[1] = "LIMIT=a b";
    run_case("code", 3, 4, PROC_EXIT, 37, 3, 4);
    run_case("ok", 3, 4, PROC_EXIT, 0, 3, 4);
    run_case("ok", 4, 5, PROC_EXIT, 0, 3, 4);
    run_case("ok", 2, 4, PROC_OVER, 0, 0, 0);
    run_case("ok", 3, 3, PROC_OVER, 1, 0, 0);
    run_case("ok", 0, 4, PROC_OVER, 0, 0, 0);
    run_case("signal", 3, 4, PROC_SIGNAL, SIGTERM, 3, 4);
    run_case("timeout", 3, 4, PROC_TIMEOUT, 0, 3, 4);
    run_case("full", 65535, 65535, PROC_EXIT, 0, 65535, 65535);
    run_case("stdout", 65535, 65535, PROC_OVER, 0, 0, 0);
    run_case("stderr", 65535, 65535, PROC_OVER, 1, 0, 0);
    spec.path = "missing-tool";
    run_case("missing", 3, 4, PROC_FAULT, FS_NOT_FOUND, 0, 0);
    NEED(cases == 13);
    spec.path = path;
    run_case("group", 3, 4, PROC_EXIT, 0, 3, 4);
    member_gone(root);
    run_case("groupSignal", 3, 4, PROC_SIGNAL, SIGTERM, 3, 4);
    member_gone(root);
    run_case("groupTimeout", 3, 4, PROC_TIMEOUT, 0, 3, 4);
    member_gone(root);
    run_case("group", 2, 4, PROC_OVER, 0, 0, 0);
    member_gone(root);
    NEED(cases == 17);
    spec.seconds = 65535;
    run_case("ok", 65535, 65535, PROC_EXIT, 0, 3, 4);
    spec.seconds = 65536;
    run_case("ok", 3, 4, PROC_FAULT, FS_IO, 0, 0);
    spec.seconds = 0;
    run_case("ok", 3, 4, PROC_FAULT, FS_IO, 0, 0);
    spec.seconds = 1;
    run_case("ok", 65536, 4, PROC_FAULT, FS_IO, 0, 0);
    run_case("ok", 3, 65536, PROC_FAULT, FS_IO, 0, 0);
    NEED(cases == 22);
    late_service(root);
    exact_file(root, "here", "", 0);
    NEED(!close(root));
    puts("s6 process: ok (13 cases, 5 arms, two stream boundaries, explicit environment, child cleanup)");
    puts("s6 process groups: ok (4 extra starts, no remaining lease after exit, signal, timeout or excess)");
    puts("s6 process caps: ok (1 start at maximum settings, 4 refusals before fork)");
    return 0;
}
