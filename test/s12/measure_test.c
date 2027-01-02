/* The numbers of one child against children with a known cost.
     measure-test MEASURE
   The program is its own child: child WORD NUMBER. M12 to M16 start the program
   MEASURE. The other cases call measure_child. A limit on wall time has room
   for a busy host. The limits on memory and CPU time are strict. */
#define _DEFAULT_SOURCE 1
#include "measure.h"
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { MIB = 1048576, PAGE = 4096, BLOCK = 5000000, WALL_MS = 10000, TEXT = 256 };

/* What a program writes, and its exit code or -1. */
typedef struct {
    char out[TEXT], err[TEXT];
    int code;
} Said;

/* A child of the program MEASURE and the test of its line. */
typedef struct {
    char *word, *number;
    int (*good)(const Measure *m);
} LineRow;

static char *self, *program;
static unsigned checks, failures;

static void touch(size_t mib)
{
    volatile unsigned char *p = malloc(mib*MIB);
    size_t i;
    if (!p)
        _exit(99);
    for (i = 0; i < mib*MIB; i += PAGE)
        p[i] = (unsigned char)(i/PAGE + 1);
}

static void rest(long ms)
{
    struct timespec t = {ms/1000, ms%1000*1000000};
    while (nanosleep(&t, &t))
        continue;
}

static long used_ms(void)
{
    struct rusage u;
    getrusage(RUSAGE_SELF, &u);
    return (u.ru_utime.tv_sec + u.ru_stime.tv_sec)*1000 + (u.ru_utime.tv_usec + u.ru_stime.tv_usec)/1000;
}

/* CPU time, most of it in the kernel. */
static void burn(long ms)
{
    while (used_ms() < ms)
        continue;
}

/* CPU time, nearly all of it user time: one look at the clock for each block of
   arithmetic, which takes about 10 ms. */
static void spin(long ms)
{
    volatile unsigned long sum = 0;
    unsigned long i;
    while (used_ms() < ms)
        for (i = 0; i < BLOCK; ++i)
            sum += i*i;
}

/* A tool of a build: a descendant with 128 MiB and 200 ms of CPU. The child has
   less. With WAITS 0 the child ends first and does not wait. */
static int parent_of_tool(int waits)
{
    pid_t pid = fork();
    if (!pid) {
        touch(128);
        burn(200);
        _exit(0);
    }
    if (pid < 0)
        return 98;
    if (waits)
        waitpid(pid, NULL, 0);
    return 0;
}

/* Signal readiness only after ignoring TERM, INT and HUP. The child ends
   after S seconds even if the guard fails. */
static void stay(long s)
{
    signal(SIGTERM, SIG_IGN);
    signal(SIGINT, SIG_IGN);
    signal(SIGHUP, SIG_IGN);
    putchar('!');
    fflush(stdout);
    rest(s*1000);
}

static int child(const char *word, long n)
{
    if (!strcmp(word, "memory"))
        touch((size_t)n);
    else if (!strcmp(word, "sleep"))
        rest(n);
    else if (!strcmp(word, "ignore")) {
        alarm(0);
        signal(SIGALRM, SIG_IGN);
        rest(n);
    } else if (!strcmp(word, "burn"))
        burn(n);
    else if (!strcmp(word, "spin"))
        spin(n);
    else if (!strcmp(word, "stay"))
        stay(n);
    else if (!strcmp(word, "tool"))
        return parent_of_tool((int)n);
    else if (!strcmp(word, "kill"))
        raise((int)n);
    else
        return (int)n;
    return 0;
}

static const char *end_name(const Measure *m)
{
    return m->end == MEASURE_SIGNAL ? "signal" : "exit";
}

static void verdict(const char *name, int ok)
{
    ++checks;
    failures += !ok;
    printf("%s M%u %s\n", ok ? "ok    " : "FAILED", checks, name);
}

static void judge(const char *name, int ok, const Measure *m)
{
    printf("       wall %lld ms, user %lld ms, system %lld ms, peak %lld bytes, %s %d\n",
           m->wall_ms, m->user_ms, m->system_ms, m->peak_bytes, end_name(m), m->code);
    verdict(name, ok);
}

static int take(char *word, char *number, unsigned limit, Measure *m)
{
    char *argv[] = {self, "child", word, number, NULL};
    memset(m, 0, sizeof(*m));
    return measure_child(argv, limit, m);
}

static int ended(const Measure *m, MeasureEnd end, int code)
{
    return m->end == end && m->code == code;
}

/* More than N MiB and at most 4 MiB for the program itself. */
static int peak_is(const Measure *m, long long n)
{
    return m->peak_bytes > n*MIB && m->peak_bytes < (n + 4)*MIB;
}

static long long cpu(const Measure *m)
{
    return m->user_ms + m->system_ms;
}

static int killed(const Measure *m)
{
    return ended(m, MEASURE_SIGNAL, SIGKILL);
}

static int has_64_mib(const Measure *m)
{
    return ended(m, MEASURE_EXIT, 0) && peak_is(m, 64);
}

static int slept(const Measure *m)
{
    return ended(m, MEASURE_EXIT, 0) && m->wall_ms >= 300 && m->wall_ms < WALL_MS && cpu(m) < 50;
}

static int spun(const Measure *m)
{
    return ended(m, MEASURE_EXIT, 0) && m->user_ms >= 200 && m->user_ms > m->system_ms;
}

static void fault(const char *what)
{
    perror(what);
    exit(2);
}

/* Reads to the end of the stream, or until TO is full. */
static void read_text(int fd, char *to)
{
    size_t n = 0;
    ssize_t got;
    while (n < TEXT - 1 && (got = read(fd, to + n, TEXT - 1 - n)) > 0)
        n += (size_t)got;
    to[n] = 0;
    close(fd);
}

/* A pipe that closes at exec. */
static void open_pipe(int *to)
{
    if (pipe(to) || fcntl(to[0], F_SETFD, FD_CLOEXEC) || fcntl(to[1], F_SETFD, FD_CLOEXEC))
        fault("pipe");
}

/* Starts ARGV[0], with more time than the limit that ARGV gives to its child. */
static pid_t start(char **argv, int out, int err)
{
    pid_t pid = fork();
    if (pid < 0)
        fault("fork");
    if (!pid) {
        if (dup2(out, 1) == 1 && dup2(err, 2) == 2) {
            alarm(90);
            execv(argv[0], argv);
        }
        _exit(127);
    }
    return pid;
}

static void listen_to(char **argv, Said *s)
{
    int out[2], err[2], status;
    pid_t pid;
    open_pipe(out);
    open_pipe(err);
    pid = start(argv, out[1], err[1]);
    close(out[1]);
    close(err[1]);
    read_text(out[0], s->out);
    read_text(err[0], s->err);
    s->code = waitpid(pid, &status, 0) == pid && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/* The text must be one line in the exact form: the numbers from it give it again. */
static int line_read(const char *text, Measure *m)
{
    char word[7], again[TEXT];
    memset(m, 0, sizeof(*m));
    if (sscanf(text, "%lld %lld %lld %lld %6s %d", &m->wall_ms, &m->user_ms, &m->system_ms,
               &m->peak_bytes, word, &m->code) != 6)
        return 0;
    m->end = strcmp(word, "signal") ? MEASURE_EXIT : MEASURE_SIGNAL;
    snprintf(again, sizeof(again), "%lld %lld %lld %lld %s %d\n", m->wall_ms, m->user_ms, m->system_ms,
             m->peak_bytes, end_name(m), m->code);
    return !strcmp(text, again);
}

/* One run of the program MEASURE: exit 0 with its line in M. */
static int line_of(char **argv, Said *s, Measure *m)
{
    listen_to(argv, s);
    return line_read(s->out, m) && !s->code;
}

/* The test process has 300 MiB. Only the small MEASURE program should fork
   the measured child, as in a real run. Linux counts pages before exec. */
static int through_measure(char *word, char *number, Measure *m)
{
    char *argv[] = {program, "60", self, "child", word, number, NULL};
    Said s;
    return line_of(argv, &s, m) && !s.err[0] && ended(m, MEASURE_EXIT, 0);
}

static int part(const char *word, const char *number, int ok, const Said *s)
{
    printf("       %s %s %s: exit %d, line \"%.*s\", standard error \"%.*s\"\n", ok ? "good" : "bad",
           word, number, s->code, (int)strcspn(s->out, "\n"), s->out, (int)strcspn(s->err, "\n"), s->err);
    return ok;
}

/* MEASURE starts MEASURE. The standard output of the inner one goes to standard
   error, so a line of it is there. Exit 2 has other causes too, so the text counts. */
static int second_refused(void)
{
    char *argv[] = {program, "60", program, "60", self, "child", "exit", "0", NULL};
    Measure m;
    Said s;
    int ok = line_of(argv, &s, &m);
    return part("measure", "60", ok && ended(&m, MEASURE_EXIT, 2) &&
                !strcmp(s.err, "measure: an earlier run is not finished\n"), &s);
}

static int lines_good(void)
{
    static const LineRow rows[] = {
        {"kill", "9", killed}, {"memory", "64", has_64_mib}, {"sleep", "300", slept}, {"spin", "300", spun}
    };
    size_t i, good = 0;
    for (i = 0; i < sizeof(rows)/sizeof(rows[0]); ++i) {
        char *argv[] = {program, "60", self, "child", rows[i].word, rows[i].number, NULL};
        Measure m;
        Said s;
        int ok = line_of(argv, &s, &m);
        good += (size_t)part(rows[i].word, rows[i].number, ok && rows[i].good(&m), &s);
    }
    return good == i;
}

/* The stream ends within WALL_MS: no process can write to it. */
static int ends(int fd)
{
    struct pollfd p = {fd, POLLIN, 0};
    char more;
    return poll(&p, 1, WALL_MS) == 1 && !read(fd, &more, 1);
}

static int starts_again(void)
{
    char *argv[] = {program, "60", self, "child", "exit", "0", NULL};
    Measure m;
    Said s;
    int ok = line_of(argv, &s, &m);
    return part("exit", "0", ok && ended(&m, MEASURE_EXIT, 0), &s);
}

/* The signal SIG ends MEASURE while its child runs. Both outputs of MEASURE are one pipe,
   which the child has too. So the end of the pipe shows that the child is gone. */
static int child_ends_with(int sig)
{
    char *argv[] = {program, "60", self, "child", "stay", "30", NULL};
    char ready;
    int to[2], status, ok, gone, again;
    pid_t pid;
    open_pipe(to);
    pid = start(argv, to[1], to[1]);
    close(to[1]);
    ok = read(to[0], &ready, 1) == 1 && ready == '!';
    ok = !kill(pid, sig) && ok;
    ok = waitpid(pid, &status, 0) == pid && WIFSIGNALED(status) && WTERMSIG(status) == sig && ok;
    gone = ends(to[0]);
    printf("       %s signal %d ends measure: its child %s\n", ok && gone ? "good" : "bad", sig,
           gone ? "is gone" : "did not close the pipe as expected");
    again = starts_again();
    close(to[0]);
    return ok && gone && again;
}

static int child_ends(void)
{
    static const int signals[] = {SIGKILL, SIGTERM};
    size_t i, good = 0;
    for (i = 0; i < sizeof(signals)/sizeof(signals[0]); ++i)
        good += (size_t)child_ends_with(signals[i]);
    return good == i;
}

int main(int argc, char **argv)
{
    Measure m;
    int ok;
    char *none[] = {"/nonexistent/program", NULL};
    self = argv[0];
    if (argc == 4 && !strcmp(argv[1], "child"))
        return child(argv[2], atol(argv[3]));
    if (argc != 2) {
        fprintf(stderr, "usage: measure-test MEASURE\n");
        return 2;
    }
    program = argv[1];
    setvbuf(stdout, NULL, _IOLBF, 0);
    ok = take("exit", "0", 60, &m);
    judge("empty child, below 4 MiB", ok && ended(&m, MEASURE_EXIT, 0) && peak_is(&m, 0), &m);
    ok = take("memory", "64", 60, &m);
    judge("64 MiB", ok && has_64_mib(&m), &m);
    ok = take("memory", "256", 60, &m);
    judge("256 MiB", ok && ended(&m, MEASURE_EXIT, 0) && peak_is(&m, 256), &m);
    ok = take("sleep", "300", 60, &m);
    judge("sleep 300 ms: wall 300 to 9999, CPU below 50", ok && slept(&m), &m);
    ok = take("burn", "300", 60, &m);
    judge("CPU 300 ms: 299 to 349, wall not less", ok && ended(&m, MEASURE_EXIT, 0) &&
          cpu(&m) >= 299 && cpu(&m) < 350 && m.wall_ms + 2 >= cpu(&m), &m);
    ok = take("exit", "7", 60, &m);
    judge("exit 7", ok && ended(&m, MEASURE_EXIT, 7), &m);
    ok = take("kill", "9", 60, &m);
    judge("killed by signal 9", ok && killed(&m), &m);
    ok = take("sleep", "20000", 1, &m);
    judge("the limit of 1 s stops a sleep of 20 s", ok && ended(&m, MEASURE_SIGNAL, SIGALRM) &&
          m.wall_ms >= 990 && m.wall_ms < WALL_MS, &m);
    memset(&m, 0, sizeof(m));
    ok = measure_child(none, 60, &m);
    judge("a program that is not there has no result", !ok, &m);
    ok = take("tool", "1", 60, &m);
    judge("tool, waited for: its peak and its CPU are in", ok && peak_is(&m, 128) && cpu(&m) >= 199, &m);
    ok = take("tool", "0", 60, &m);
    judge("tool, not waited for: not in", ok && peak_is(&m, 0) && cpu(&m) < 50, &m);
    touch(300);
    ok = through_measure("exit", "0", &m);
    judge("empty child of a parent with 300 MiB", ok && peak_is(&m, 0), &m);
    ok = through_measure("memory", "64", &m);
    judge("64 MiB child of a parent with 300 MiB", ok && peak_is(&m, 64), &m);
    verdict("measure started by measure: exit 2, a refusal and no line", second_refused());
    verdict("the line of the program: signal 9, 64 MiB, a sleep and user time", lines_good());
    verdict("measure ended by signal 9 and 15: its child is gone, and the lock is free", child_ends());
    ok = take("ignore", "5000", 1, &m);
    judge("the guard stops a child that cancels and ignores the alarm",
          ok && killed(&m) && m.wall_ms >= 1990 && m.wall_ms < WALL_MS, &m);
    printf("measure: %s (%u checks, %u failures)\n", failures ? "FAILED" : "ok", checks, failures);
    return failures != 0;
}
