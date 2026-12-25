/* The exit of `build --session`, and the hold of an interrupt around the build
   reply. The test has the text of runcli.c. The session and the run are false,
   so no action starts and no proof is made. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include <signal.h>
#include <stdio.h>
#include <sys/wait.h>
#include <time.h>
#include "../../src/runtime.h"

/* The test stands between runcli.c and some functions that it calls. The
   headers come first, so the macros do not change a declaration. */
static SessionWork *false_begin(BuildTree *tree, const RunOptions *o, FsCode *recovery);
static int false_end(SessionWork *w, BuildTree *tree, const BuildGraph *g, const RunOptions *o,
                     const LiveRun *run, const char *status);
static void false_run(BuildTree *tree, const BuildGraph *g, const RunOptions *o,
                      LiveRun *run, FsCode recovery);
static void note_print(void);
#define session_begin false_begin
#define session_end false_end
#define execute_files(t, g, o, r) false_run(t, g, o, r, FS_OK)
#define execute_recovered false_run
#define printf(...) (note_print(), printf(__VA_ARGS__))
#define puts(text) (note_print(), puts(text))
#include "../../src/runcli.c"
#undef puts
#undef printf
#undef execute_files
#undef execute_recovered
#undef session_end
#undef session_begin
#include "../files.h"

/* Limits in seconds. The child stops first, so the parent can report it. */
enum { NO_SESSION = -1, CHILD_LIMIT = 20, PARENT_LIMIT = 40, INTERRUPTS = 30, SPARE = 4096 };

/* What the false session does. */
typedef struct {
    int line;   /* the status that it gives */
    int hit;    /* 1: an interrupt comes after the session line, or before a refusal */
    int refuse; /* 1: the session cannot begin */
    int ready;  /* the descriptor that tells the parent of the run, or 0 */
} Play;

/* What the test sees in one call of build_session. */
typedef struct {
    unsigned prints, actions, lines;
    int first, last; /* the hold at the first and at the last print call */
    int open, whole; /* no hold and a complete build reply, at the session line */
} Seen;

typedef struct { int line, status, hit, want; } ExitRow;

static const ExitRow exits[] = {
    {NO_SESSION, 0, 1, 130}, {NO_SESSION, 1, 1, 130}, {NO_SESSION, 2, 1, 130},
    {0, 0, 1, 0}, {0, 2, 1, 2}, {1, 1, 1, 130}, {1, 2, 1, 130},
    {130, 130, 1, 130}, {130, 2, 1, 130},
    {0, 0, 0, 0}, {0, 1, 0, 1}, {0, 2, 0, 2}, {1, 0, 0, 0}, {1, 1, 0, 1}, {1, 2, 0, 2}
};

/* The build reply of an empty graph and an empty run. */
static const char reply[] =
    "{\"schema\":\"kiln-build-v1\",\"target\":\"none\",\"slots\":[],\"status\":\"Ok\","
    "\"starts\":0,\"executed\":[],\"hit\":[],\"steps\":[]}\n";
static const char line_after_stop[] = "{\"stop\":1}\n";

static Play play;
static Seen seen;
static PlanRequest plan;
static Invocation request;
static LiveRun live;
static FILE *results; /* stdout is a part of the test, so the results go here */
static unsigned noted, missed;

static void note(const char *name, int ok)
{
    ++noted;
    missed += !ok;
    fprintf(results, "%s %s\n", ok ? "ok" : "FAIL", name);
    fflush(results);
}

static int held(void)
{
    sigset_t now;
    NEED(!sigprocmask(SIG_BLOCK, NULL, &now));
    return sigismember(&now, SIGINT) == 1;
}

/* The bytes that a reader of the file has. The stdio buffer does not count. */
static int file_holds(const char *text)
{
    char bytes[sizeof(reply) + SPARE];
    size_t n = strlen(text);
    return pread(STDOUT_FILENO, bytes, sizeof(bytes), 0) == (ssize_t)n &&
           !memcmp(bytes, text, n);
}

static void note_print(void)
{
    seen.last = held();
    if (!seen.prints++)
        seen.first = seen.last;
}

static SessionWork *false_begin(BuildTree *tree, const RunOptions *o, FsCode *recovery)
{
    static char work;
    *recovery = FS_OK;
    if (play.refuse && play.hit)
        raise(SIGINT);
    return play.refuse ? NULL : (SessionWork *)(void *)&work;
}

static void false_run(BuildTree *tree, const BuildGraph *g, const RunOptions *o,
                      LiveRun *run, FsCode recovery)
{
    NEED(recovery == FS_OK);
    ++seen.actions;
    if (play.ready)
        NEED(write(play.ready, "r", 1) == 1);
}

static int false_end(SessionWork *w, BuildTree *tree, const BuildGraph *g, const RunOptions *o,
                     const LiveRun *run, const char *status)
{
    ++seen.lines;
    seen.open = !held();
    seen.whole = file_holds(reply);
    fprintf(stdout, "{\"stop\":%d}\n", *o->stop != 0);
    if (play.hit)
        raise(SIGINT);
    return play.line;
}

/* A command starts with an empty file and with no record of the last one. */
static void start_command(void)
{
    NEED(!fflush(stdout) && !ferror(stdout) && !ftruncate(STDOUT_FILENO, 0));
    memset(&play, 0, sizeof(play));
    memset(&seen, 0, sizeof(seen));
    NEED(file_begin(&request));
}

/* Also test that the interrupt came. Without it a row shows nothing. */
static int exit_holds(const ExitRow *row)
{
    int given = row->line, came;
    start_command();
    play.line = row->line;
    play.hit = row->hit;
    if (row->line == NO_SESSION)
        raise(SIGINT);
    else
        given = build_session(NULL, &plan, &request, &live);
    came = interrupted;
    return file_end(row->status) == row->want && given == row->line && came == row->hit;
}

static void exit_checks(void)
{
    char name[96], session[32];
    const ExitRow *row;
    for (row = exits; row < exits + sizeof(exits) / sizeof(*exits); ++row) {
        snprintf(session, sizeof(session), row->line == NO_SESSION ? "no session" : "session %d",
                 row->line);
        snprintf(name, sizeof(name), "E1 %s, status %d, %s: exit %d", session, row->status,
                 row->hit ? "interrupt" : "no interrupt", row->want);
        note(name, exit_holds(row));
    }
}

static void hold_checks(void)
{
    start_command();
    NEED(!build_session(NULL, &plan, &request, &live) && !file_end(0));
    note("E2 the first print call has the hold", seen.prints > 1 && seen.first);
    note("E2 the last print call has the hold", seen.prints > 1 && seen.last);
    note("E2 the session line starts with no hold", seen.lines == 1 && seen.open);
    note("E2 the build reply is in the file before the session line", seen.whole);
}

/* A write of many bytes can fail while there is room for less. So the last
   writes have one byte. */
static size_t fill_pipe(int fd)
{
    static const size_t sizes[] = {SPARE, 1};
    static char dots[SPARE];
    size_t i, total = 0;
    ssize_t n;
    int flags = fcntl(fd, F_GETFL);
    NEED(flags != -1 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) != -1);
    for (i = 0; i < 2; ++i) {
        while ((n = write(fd, dots, sizes[i])) > 0)
            total += (size_t)n;
        NEED(n == -1 && errno == EAGAIN);
    }
    NEED(fcntl(fd, F_SETFL, flags) != -1);
    return total;
}

/* The end is _exit, because the buffers of stdio belong to the parent. */
static void pipe_child(int out, int ready)
{
    int status;
    alarm(CHILD_LIMIT);
    NEED(dup2(out, STDOUT_FILENO) == STDOUT_FILENO && !close(out));
    NEED(!setvbuf(stdout, NULL, _IONBF, 0) && file_begin(&request));
    play.ready = ready;
    status = build_session(NULL, &plan, &request, &live);
    _exit(file_end(status));
}

/* The first write of the reply waits for the reader. Each interrupt comes in
   that time, because the parent reads nothing before the last one. */
static size_t pipe_bytes(size_t filled, const int *out, const int *ready, char *bytes, int *status)
{
    const struct timespec pause = {0, 10000000};
    size_t got = 0;
    ssize_t n;
    char mark;
    int i;
    pid_t child = fork();
    NEED(child >= 0);
    if (!child) {
        NEED(!close(out[0]) && !close(ready[0]));
        pipe_child(out[1], ready[1]);
    }
    alarm(PARENT_LIMIT);
    NEED(!close(out[1]) && !close(ready[1]) && read(ready[0], &mark, 1) == 1);
    for (i = 0; i < INTERRUPTS; ++i) {
        NEED(!kill(child, SIGINT));
        nanosleep(&pause, NULL);
    }
    while ((n = read(out[0], bytes + got, filled + SPARE - got)) > 0)
        got += (size_t)n;
    NEED(!n && !close(out[0]) && !close(ready[0]));
    NEED(waitpid(child, status, 0) == child);
    alarm(0);
    return got;
}

static void pipe_checks(void)
{
    const size_t size = strlen(reply);
    int out[2], ready[2], status = 0;
    size_t filled, got;
    char *bytes, *text;
    NEED(!pipe(out) && !pipe(ready));
    filled = fill_pipe(out[1]);
    bytes = calloc(1, filled + SPARE + 1);
    NEED(bytes);
    got = pipe_bytes(filled, out, ready, bytes, &status);
    NEED(got >= filled);
    text = bytes + filled;
    got -= filled;
    note("E3 the pipe has the whole build reply", got >= size && !memcmp(text, reply, size));
    note("E3 then it has the session line and no more",
         got == size + strlen(line_after_stop) && !strcmp(text + size, line_after_stop));
    note("E3 the session sees the interrupt", strstr(text, line_after_stop) != NULL);
    note("E3 the child ends with 0", WIFEXITED(status) && !WEXITSTATUS(status));
    free(bytes);
}

static void refusal_checks(void)
{
    int status;
    start_command();
    play.refuse = 1;
    status = build_session(NULL, &plan, &request, &live);
    note("E4 no session: exit 1", status == 1 && file_end(status) == 1);
    note("E4 no session: no action", !seen.actions && !seen.lines);
    NEED(!fflush(stdout));
    note("E4 no session: no byte on stdout", !seen.prints && file_holds(""));

    start_command();
    play.refuse = play.hit = 1;
    status = build_session(NULL, &plan, &request, &live);
    note("E4 an interrupt and no session: exit 130", interrupted && file_end(status) == 130);
}

/* A parent can give a signal mask to this program. The test needs an open one. */
static void open_signals(void)
{
    sigset_t open;
    sigemptyset(&open);
    sigaddset(&open, SIGINT);
    sigaddset(&open, SIGALRM);
    NEED(signal(SIGALRM, SIG_DFL) != SIG_ERR && !sigprocmask(SIG_UNBLOCK, &open, NULL));
}

#undef main
int main(int argc, char **argv)
{
    int root, file;
    NEED(argc == 2);
    open_signals();
    root = test_tree(argv[1]);
    file = openat(root, "output/reply", O_RDWR | O_CREAT | O_EXCL | O_APPEND, 0600);
    results = fdopen(dup(STDOUT_FILENO), "w");
    NEED(results && file >= 0 && dup2(file, STDOUT_FILENO) == STDOUT_FILENO);
    NEED(!close(file) && !close(root));
    plan.target = "none";
    /* The pipe goes first: setvbuf must come before the first use of stdout. */
    pipe_checks();
    exit_checks();
    hold_checks();
    refusal_checks();
    fprintf(results, "s12 session exit: %s (%u checks, %u failed)\n",
            missed ? "FAIL" : "ok", noted, missed);
    return missed != 0;
}
