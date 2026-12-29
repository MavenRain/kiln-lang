/* S12 U7: the wait of the server for one descriptor, the reader of a head, one
   connection, and the command `serve`.
   Each check has its own process with a time limit, so a crash or an endless
   loop is one failed check.
   Exit 0: all checks passed. Exit 1: a check failed. Exit 2: the setup has a
   fault, and the test has no result. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "../../src/air_internal.h"
#include "../../src/database.h"
#include "../../src/runtime.h"

/* The test stands between the server and its client, its clock and its memory.
   The headers come first, so the macros do not change a declaration. */
static int hooked_pselect(int n, fd_set *in, fd_set *out, fd_set *err, const struct timespec *limit, const sigset_t *mask);
static int fast_clock(clockid_t id, struct timespec *out);
static ssize_t counted_read(int fd, void *p, size_t n);
static ssize_t hooked_write(int fd, const void *p, size_t n);
static void *counted_malloc(size_t n);
static void *counted_calloc(size_t n, size_t size);
static void counted_free(void *p);
static int kept_bind(int fd, const struct sockaddr *name, socklen_t size);
static int hooked_accept(int fd, struct sockaddr *name, socklen_t *size);
static AirError counted_shape(const AirStatement *s, AirShape *shape);
static AirError fake_session(const AirStatement *s, const AirTags *tags, const AirSessionDigest *session,
                             const AirInitial *first, const unsigned char *data, size_t n);
#define clock_gettime(id, out) fast_clock(id, out)
#define pselect(n, in, out, err, limit, mask) hooked_pselect(n, in, out, err, limit, mask)
#include "../../src/command.c"
#undef pselect
#define read(fd, p, n) counted_read(fd, p, n)
#define write(fd, p, n) hooked_write(fd, p, n)
#define malloc(n) counted_malloc(n)
#define calloc(n, size) counted_calloc(n, size)
#define free(p) counted_free(p)
#define bind(fd, name, size) kept_bind(fd, name, size)
#define accept(fd, name, size) hooked_accept(fd, name, size)
#define air_shape(s, shape) counted_shape(s, shape)
#define air_verify_session(s, tags, session, first, data, n) fake_session(s, tags, session, first, data, n)
#include "../../src/runproof.c"
#undef clock_gettime
#undef read
#undef write
#undef malloc
#undef calloc
#undef free
#undef bind
#undef accept
#undef air_shape
#undef air_verify_session
/* kernel.h has a different `fault`. */
#define fault harness_fault
#include "harness.h"

enum {
    NO_RESULT = 2,     /* the exit after a setup fault */
    LIMIT = 20,        /* seconds for one check */
    NO_END = -1,       /* a wait with no time limit */
    SHORT_MS = 200,
    LONG_MS = 5000,    /* a correct wait does not use this time */
    SIGNALS = 40,      /* one each 50 ms, so they stop after 2000 ms */
    SIGNALS_END_MS = 2000,
    HEAD_PORT = 8080,  /* the bound port for the reader of a head */
    HEAD_ROOM = 8194,  /* the longest input and one byte */
    HEAD_SHOWN = 480,  /* the bytes of an input or a reply in a message */
    RUN_AT = 12,       /* the run identifier in a statement */
    CHECK_S = 2,       /* a slow check: longer than REQUEST_MS */
    CLIENT_MS = 10000, /* the client waits no longer for one server */
    USAGE_MS = 3000,   /* the same for a command that starts no server */
    STEP_MS = 5,       /* between two looks at the server */
    FAST = 20,         /* the 30 s of a request are 1500 ms */
    REQUEST_MS = 1500,
    CLOSE_MS = 1000,   /* the limit of the write and of the discard */
    FLOOD_MS = 900,    /* the same limit when the server always has input */
    SLOW_MS = 50,      /* one byte of a slow head */
    SLOW_BYTES = 100,  /* a part of a head with a body of 5 bytes (109 bytes) */
    SLOW_CAP = 60,     /* in REQUEST_MS the server reads fewer bytes */
    FILES = 32,        /* the descriptors of a server that must close each connection */
    LAST_FILE = 1100,  /* an open descriptor over FD_SETSIZE */
    ROUNDS = 25,       /* four connections each: more than FILES */
    MORE_BYTES = 100000, /* after a body */
    AFTER_BLOCK = 64   /* zero bytes after each block of malloc in the server */
};

/* The bytes of a head and the correct answer. LENGTH and EXPECTS are for the answer 0. If SIZE is not 0, the
   input has SIZE bytes: HEAD, then the letter x as often as necessary, then TAIL. */
typedef struct {
    const char *head;
    size_t n;
    int want;
    size_t length;
    int expects;
    size_t size;
    const char *tail;
} Input;

/* A row has a function, or a list of inputs and the check of one input. */
typedef struct { const char *name; int (*run)(void); const Input *in; size_t count; int (*each)(const Input *in); } Row;

/* What a server did. The client can read it after the end of the server. */
typedef struct {
    size_t arrived;       /* the bytes that it read */
    unsigned writes;      /* the calls of write */
    unsigned allocations; /* the calls of malloc and calloc */
    unsigned shapes;      /* the calls of air_shape: the check of a complete statement makes one */
    unsigned sessions;    /* the calls of step 7 */
    unsigned faults;      /* the reads that gave EINTR or EAGAIN */
    int blocks;           /* the blocks that are not free */
    long ms;              /* from the start of the client to the end of http_connection */
    uint32_t address;     /* the address that bind got */
    unsigned accepts;     /* the calls of accept */
    unsigned resets;      /* the reads that gave ECONNRESET */
    int idle_blocks;      /* the most blocks that were not free at a wait for a connection */
    int write_error;      /* the errno of the last write that failed, or 0 */
    int waiting, gone;    /* the server waits until the client is gone; the client is gone */
} Seen;

static unsigned checks, failures;
static unsigned waits; /* the calls of pselect */
static long long first_limit, last_limit; /* the limits of these calls in ns, or NO_END */
static int near_end, far_end; /* a socket pair: the wait has the near end */
static sigset_t open_mask;
static volatile sig_atomic_t stopped;
static Seen *seen; /* shared with the server */
static int scale = 1; /* the clock of the server is SCALE times faster */
static int pause_at_wait; /* seconds lost after the first wait gets its time limit */
static int no_output; /* each write of the server gives EAGAIN */
static int endless_input; /* a wait for input starts when input is there */
static int short_output; /* each write takes 1 byte, and the calls 2 and 3 give EINTR and EAGAIN */
static int short_input; /* each read takes 1 byte */
static int bad_input; /* the first two reads give EINTR and EAGAIN */
static int no_body, no_work; /* the next malloc, or the next calloc, gives NULL */
static AirError once_shape, once_check; /* the first answer of air_shape and of step 7, or AIR_OK */
static int slow_check; /* the seconds of step 7 */
static char record_dir[S12_PATH]; /* no file is in it at the start of a row */
static char absent_dir[S12_PATH]; /* no directory has this name */
static const char *server_dir = record_dir; /* the DIR of the server */
static char record_name[65], record_path[S12_PATH]; /* the record of A */
static Blob record_a;
static Blob good; /* a request with a good statement and its proof file */
static Blob wrong; /* the same request with a wrong proof */
static size_t good_head, good_statement; /* the bytes of the head and of the statement in them */
static char linked_name[65], linked_path[S12_PATH]; /* the record of B */
static Blob record_b;
static Blob linked; /* the good request of B, which has two links to A */
static size_t linked_head, linked_statement;
static int client; /* the end of the client */
static struct timespec began; /* the start of the last client, or of the server before the first one */
static pid_t server;
static char langc[S12_PATH]; /* the command of the build */
static unsigned bound_port; /* the port of the URL line */
static int streams[2]; /* the output of the command and its messages */
static char texts[2][1024], url[64]; /* the bytes of both, and the URL line or an empty text */
static size_t used[2]; /* the bytes in TEXTS */
static long command_ms = CLIENT_MS; /* the command must end in this time */
static int output_closed; /* the output of the command has no reader */
static int check_signal; /* the server gets this signal in step 7 */
static int interrupt_output; /* the first write takes 1 byte, and SIGINT comes in it */
static int bad_accepts; /* the calls 1, 2, 3 and 5 of accept have a fault */
static int leave_in_check, leave_in_write; /* step 7, or the first write, starts when the client is gone */
static int few_files; /* the server can have only FILES descriptors */
static char reply[1024];
static size_t replied; /* the bytes in REPLY */
static long replied_ms; /* from the start of the client to the first of them */

int kiln_main(int argc, char **argv);

/* A setup fault is not a result of a check. */
static void need(int ok, const char *what)
{
    if (ok)
        return;
    printf("SETUP FAULT in %s: %s\n", what, fault[0] ? fault : strerror(errno));
    exit(NO_RESULT);
}

/* The real wait has the same end as the fast clock. With ENDLESS_INPUT it starts when input is there, so it
   says ready also for a rest of 0. */
static int hooked_pselect(int n, fd_set *in, fd_set *out, fd_set *err, const struct timespec *limit, const sigset_t *mask)
{
    struct pollfd input = {n - 1, POLLIN, 0};
    struct timespec part;
    last_limit = limit ? limit->tv_sec*1000000000LL + limit->tv_nsec : NO_END;
    if (!waits++)
        first_limit = last_limit;
    part.tv_sec = last_limit/scale/1000000000;
    part.tv_nsec = last_limit/scale%1000000000;
    if (endless_input && in)
        poll(&input, 1, NO_END);
    if (!limit && seen->blocks > seen->idle_blocks)
        seen->idle_blocks = seen->blocks;
    return pselect(n, in, out, err, limit ? &part : NULL, mask);
}

/* The time goes SCALE times faster from the first call. */
static int fast_clock(clockid_t id, struct timespec *out)
{
    static struct timespec first;
    long long ns;
    if (clock_gettime(id, out))
        return -1;
    if (!first.tv_sec && !first.tv_nsec)
        first = *out;
    ns = ((out->tv_sec - first.tv_sec)*1000000000LL + out->tv_nsec - first.tv_nsec)*scale + first.tv_nsec;
    out->tv_sec = first.tv_sec + ns/1000000000;
    if (waits)
        out->tv_sec += pause_at_wait;
    out->tv_nsec = ns%1000000000;
    return 0;
}

static ssize_t counted_read(int fd, void *p, size_t n)
{
    ssize_t got;
    if (bad_input && seen->faults < 2) {
        errno = seen->faults++ ? EAGAIN : EINTR;
        return -1;
    }
    got = read(fd, p, short_input && n ? 1 : n);
    seen->resets += got < 0 && errno == ECONNRESET;
    seen->arrived += got > 0 ? (size_t)got : 0;
    return got;
}

/* The server waits here until the client is gone. The alarm of the server is the limit. */
static void wait_for_client(void)
{
    const struct timespec step = {0, STEP_MS*1000000};
    seen->waiting = 1;
    while (!seen->gone)
        nanosleep(&step, NULL);
}

/* The reset of the client is at FD when this returns. Linux gives ECONNRESET to the next call and EPIPE only after it.
   SO_ERROR takes the first one away, so the next write gets EPIPE on each host, and SIGPIPE if this signal is not ignored.
   The end of the input is no sign of the reset: a client that only closed gives it first. */
static void wait_for_reset(int fd)
{
    const struct timespec step = {0, STEP_MS*1000000};
    int error = 0;
    socklen_t size = sizeof(error);
    wait_for_client();
    while (!getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) && !error)
        nanosleep(&step, NULL);
}

static ssize_t hooked_write(int fd, const void *p, size_t n)
{
    ssize_t k;
    ++seen->writes;
    if (interrupt_output && seen->writes == 1) {
        k = write(fd, p, n ? 1 : 0);
        kill(getpid(), SIGINT);
        return k;
    }
    if (leave_in_check && seen->writes == 1)
        return write(fd, p, n ? 1 : 0);
    if ((leave_in_write && seen->writes == 1) || (leave_in_check && seen->writes == 2))
        wait_for_reset(fd);
    if (!no_output && !(short_output && (seen->writes == 2 || seen->writes == 3))) {
        k = write(fd, p, short_output && n ? 1 : n);
        seen->write_error = k < 0 ? errno : seen->write_error;
        return k;
    }
    errno = short_output && seen->writes == 2 ? EINTR : EAGAIN;
    return -1;
}

/* Zero bytes come after the block. A word from a body of 1 to 3 bytes then has one value in each run. */
static void *counted_malloc(size_t n)
{
    unsigned char *p = no_body ? NULL : malloc(n + AFTER_BLOCK);
    if (p)
        memset(p + n, 0, AFTER_BLOCK);
    no_body = 0;
    ++seen->allocations;
    seen->blocks += p != NULL;
    return p;
}

static void *counted_calloc(size_t n, size_t size)
{
    void *p = no_work ? NULL : calloc(n, size);
    no_work = 0;
    ++seen->allocations;
    seen->blocks += p != NULL;
    return p;
}

static void counted_free(void *p)
{
    seen->blocks -= p != NULL;
    free(p);
}

static int kept_bind(int fd, const struct sockaddr *name, socklen_t size)
{
    seen->address = ntohl(((const struct sockaddr_in *)name)->sin_addr.s_addr);
    return bind(fd, name, size);
}

/* With BAD_ACCEPTS the connection stays in the queue after each fault, so the next wait is ready at once. */
static int hooked_accept(int fd, struct sockaddr *name, socklen_t *size)
{
    static const int faults[] = {ECONNABORTED, EINTR, EAGAIN, 0, EMFILE};
    const unsigned call = seen->accepts++;
    const int one = bad_accepts ? faults[call < 4 ? call : 4] : 0;
    if (!one)
        return accept(fd, name, size);
    errno = one;
    return -1;
}

static AirError counted_shape(const AirStatement *s, AirShape *shape)
{
    const AirError once = once_shape;
    once_shape = AIR_OK;
    ++seen->shapes;
    return once ? once : air_shape(s, shape);
}

/* Step 7 with no real proof. The byte 00 is the good proof. */
static AirError fake_session(const AirStatement *s, const AirTags *tags, const AirSessionDigest *session,
                             const AirInitial *first, const unsigned char *data, size_t n)
{
    const struct timespec step = {slow_check, 0};
    const AirError once = once_check;
    (void)s;
    (void)tags;
    (void)session;
    (void)first;
    once_check = AIR_OK;
    ++seen->sessions;
    nanosleep(&step, NULL);
    if (leave_in_check)
        wait_for_client();
    if (check_signal)
        kill(getpid(), check_signal);
    if (once)
        return once;
    return n == 1 && !data[0] ? AIR_OK : AIR_CONSTRAINT;
}

static void on_signal(int number)
{
    if (number == SIGINT)
        stopped = 1;
}

/* The state of the server at a wait: SIGINT is blocked, and open_mask is the mask without this block. */
static void wait_setup(void)
{
    struct sigaction action;
    sigset_t held;
    int fd[2] = {-1, -1};
    memset(&action, 0, sizeof(action));
    action.sa_handler = on_signal;
    sigemptyset(&action.sa_mask);
    sigemptyset(&held);
    sigaddset(&held, SIGINT);
    need(!sigaction(SIGINT, &action, NULL) && !sigaction(SIGUSR1, &action, NULL)
         && !sigprocmask(SIG_BLOCK, &held, &open_mask), "signals");
    sigdelset(&open_mask, SIGINT);
    sigdelset(&open_mask, SIGUSR1);
    need(!socketpair(AF_UNIX, SOCK_STREAM, 0, fd) && !fcntl(fd[0], F_SETFL, O_NONBLOCK)
         && !fcntl(fd[1], F_SETFL, O_NONBLOCK), "socketpair");
    near_end = fd[0];
    far_end = fd[1];
}

/* The time of the monotonic clock after MS from now. */
static void end_in(struct timespec *end, long ms)
{
    need(!clock_gettime(CLOCK_MONOTONIC, end), "clock");
    end->tv_nsec += ms % 1000*1000000;
    end->tv_sec += ms/1000 + end->tv_nsec/1000000000;
    end->tv_nsec %= 1000000000;
}

static int wait_is(WaitCode want, int fd, int writes, long ms)
{
    static const char *const text[] = {"WAIT_READY", "WAIT_TIME", "WAIT_STOP", "WAIT_FAULT"};
    struct timespec end;
    WaitCode got;
    end_in(&end, ms == NO_END ? 0 : ms);
    got = descriptor_wait(fd, writes, ms == NO_END ? NULL : &end, &open_mask, &stopped);
    if (got != want)
        printf("    descriptor_wait gives %s, want %s\n", (unsigned)got < 4 ? text[got] : "no known code", text[want]);
    return got == want;
}

static int time_over(void)
{
    need(write(far_end, "x", 1) == 1, "input");
    return wait_is(WAIT_TIME, near_end, 0, 0);
}

/* The socket has room, but the process resumes after the end of the wait. */
static int late_output(void)
{
    pause_at_wait = 6;
    return wait_is(WAIT_TIME, near_end, 1, LONG_MS) && waits == 1;
}

/* Send SIGUSR1 to the check each 50 ms. The end of the check also ends this process. */
static pid_t signals_start(void)
{
    const struct timespec step = {0, 50000000};
    const pid_t check = getpid();
    const pid_t pid = fork();
    int i;
    need(pid >= 0, "signals");
    if (pid)
        return pid;
    alarm(LIMIT);
    for (i = 0; i < SIGNALS && !kill(check, SIGUSR1); ++i)
        nanosleep(&step, NULL);
    _exit(0);
}

/* If each signal starts the full limit again, the wait is longer than the signals. If a test of the clock
   hides this, the last limit shows it. */
static int time_with_signals(void)
{
    struct timespec start;
    long ms;
    int ok;
    pid_t pid = signals_start(), got;
    end_in(&start, 0);
    ok = wait_is(WAIT_TIME, near_end, 0, 300);
    ms = elapsed_ms(&start);
    kill(pid, SIGKILL);
    do {
        got = waitpid(pid, NULL, 0);
    } while (got < 0 && errno == EINTR);
    need(got == pid, "signals");
    if (ok && (ms < 300 || ms >= SIGNALS_END_MS)) {
        printf("    the wait took %ld ms, want 300 or more and less than %d\n", ms, SIGNALS_END_MS);
        return 0;
    }
    need(!ok || waits > 1 || setup_fault("no signal in the wait", "SIGUSR1"), "signals");
    if (ok && last_limit >= first_limit)
        printf("    pselect got the full limit again after a signal\n");
    return ok && last_limit < first_limit;
}

static int stop_with_input(void)
{
    sigset_t pending;
    need(write(far_end, "x", 1) == 1 && !kill(getpid(), SIGINT) && !sigpending(&pending)
         && sigismember(&pending, SIGINT) == 1 && !stopped, "a pending SIGINT");
    return wait_is(WAIT_STOP, near_end, 0, NO_END);
}

static int full_then_empty(void)
{
    char block[4096] = {0};
    while (write(near_end, block, sizeof(block)) > 0)
        ;
    need(errno == EAGAIN, "a full buffer");
    if (!wait_is(WAIT_TIME, near_end, 1, SHORT_MS))
        return 0;
    while (read(far_end, block, sizeof(block)) > 0)
        ;
    need(errno == EAGAIN, "an empty buffer");
    return wait_is(WAIT_READY, near_end, 1, LONG_MS);
}

/* The system can refuse the count of pselect after a write outside of the set. So no call is permitted. */
static int not_in_a_set(void)
{
    int ok = wait_is(WAIT_FAULT, FD_SETSIZE, 0, SHORT_MS) && wait_is(WAIT_FAULT, -1, 0, SHORT_MS);
    if (ok && waits)
        printf("    pselect got a descriptor that is not in a set\n");
    return ok && !waits;
}

/* The bytes of one input. OUT has HEAD_ROOM bytes, so one byte is free after the longest input. */
static size_t input_bytes(const Input *in, unsigned char *out)
{
    const size_t n = in->size ? in->size : in->n, tail = in->tail ? strlen(in->tail) : 0;
    need(in->n + tail <= n && n < HEAD_ROOM, "the size of an input");
    memcpy(out, in->head, in->n);
    memset(out + in->n, 'x', n - tail - in->n);
    if (tail)
        memcpy(out + n - tail, in->tail, tail);
    return n;
}

static void show_bytes(const unsigned char *p, size_t n)
{
    size_t i;
    for (i = 0; i < n && i < HEAD_SHOWN; ++i)
        if (p[i] == '\r' || p[i] == '\n')
            printf(p[i] == '\r' ? "\\r" : "\\n");
        else
            printf(p[i] < 32 || p[i] > 126 ? "\\x%02x" : "%c", p[i]);
    printf("%s\n", i < n ? "..." : "");
}

/* ARRIVED bytes are there, and the head has the first N of them. */
static int head_is(const Input *in, const unsigned char *p, size_t n, size_t arrived)
{
    HttpHead got = {0, 0, -1};
    const int status = http_head(p, arrived, HEAD_PORT, &got);
    const int same = got.bytes == n && got.length == in->length && got.expects == in->expects;
    if (status == in->want && (status || same))
        return 1;
    printf("    http_head gives %d, want %d", status, in->want);
    if (!status && !in->want)
        printf(", with bytes %zu, length %zu, expects %d, want %zu, %zu, %d", got.bytes, got.length, got.expects,
               n, in->length, in->expects);
    printf(", for %zu bytes: ", arrived);
    show_bytes(p, arrived);
    return 0;
}

/* The end of the head is the same for a search from the start and for one from its last 4 bytes. It is not
   there when the last of these bytes did not arrive. */
static int end_is(const unsigned char *p, size_t n)
{
    size_t want = 0, all, last, less, i;
    for (i = 0; !want && i + 4 <= n; ++i)
        want = memcmp(p + i, "\r\n\r\n", 4) ? 0 : i + 4;
    all = http_head_end(p, n, 0);
    last = want ? http_head_end(p, n, want - 4) : 0;
    less = want ? http_head_end(p, want - 1, 0) : 0;
    if (all == want && last == want && !less)
        return 1;
    printf("    http_head_end gives %zu, want %zu; from the last 4 bytes %zu; with one byte less %zu, want 0\n",
           all, want, last, less);
    return 0;
}

/* A good head has the same answer when a byte of the body came with it. */
static int input_ok(const Input *in)
{
    static unsigned char p[HEAD_ROOM];
    const size_t n = input_bytes(in, p);
    int head, end;
    p[n] = 'b';
    head = head_is(in, p, n, n) && (in->want || head_is(in, p, n, n + 1));
    end = end_is(p, n);
    return head && end;
}

/* All inputs of a row run, also after a wrong answer. */
static int inputs_ok(const Row *row)
{
    size_t i;
    int ok = 1;
    for (i = 0; i < row->count; ++i)
        ok = row->each(row->in + i) && ok;
    return ok;
}

/* Start a server for one connection. Its process has a time limit of its own. */
static void server_start(void)
{
    int fd[2] = {-1, -1};
    memset(seen, 0, sizeof(*seen));
    replied = 0;
    need(!socketpair(AF_UNIX, SOCK_STREAM, 0, fd) && !fcntl(fd[0], F_SETFL, O_NONBLOCK), "a connection");
    end_in(&began, 0);
    server = fork();
    need(server >= 0, "server");
    if (!server) {
        HttpServer s;
        alarm(LIMIT);
        close(fd[0]);
        memset(&s, 0, sizeof(s));
        s.record = server_dir;
        s.stop = &stopped;
        s.open = open_mask;
        s.port = HEAD_PORT;
        http_connection(&s, fd[1]);
        seen->ms = elapsed_ms(&began);
        _exit(0);
    }
    close(fd[1]);
    client = fd[0];
}

/* Wait for the end of the server. One that goes on is stopped, and this is a failure. */
static int server_end(void)
{
    const struct timespec step = {0, 5000000};
    int status = 0;
    pid_t got;
    while (!(got = waitpid(server, &status, WNOHANG)) && elapsed_ms(&began) < CLIENT_MS)
        nanosleep(&step, NULL);
    need(got >= 0, "server");
    if (!got) {
        kill(server, SIGKILL);
        need(waitpid(server, NULL, 0) == server, "server");
        printf("    the server did not close in %d ms\n", CLIENT_MS);
    } else if (!WIFEXITED(status) || WEXITSTATUS(status))
        printf("    the server has the wait status %d\n", status);
    else if (seen->blocks)
        printf("    the server has %d blocks that are not free\n", seen->blocks);
    else
        return 1;
    return 0;
}

/* Send N bytes. 0 if the server closed or the time is over: the reply then shows the result. */
static int send_bytes(const void *p, size_t n)
{
    struct pollfd room = {client, POLLOUT, 0};
    size_t done = 0;
    ssize_t k = 0;
    while (done < n && (k >= 0 || errno == EAGAIN) && elapsed_ms(&began) < CLIENT_MS) {
        if (k < 0)
            poll(&room, 1, SLOW_MS);
        k = write(client, (const char *)p + done, n - done);
        done += k > 0 ? (size_t)k : 0;
    }
    return done == n;
}

/* Read the reply up to the end of the output. */
static int output_ends(void)
{
    struct pollfd input = {client, POLLIN, 0};
    ssize_t n = 1;
    long left;
    while (n > 0 && replied < sizeof(reply) && (left = CLIENT_MS - elapsed_ms(&began)) > 0)
        if (poll(&input, 1, (int)left) > 0) {
            n = read(client, reply + replied, sizeof(reply) - replied);
            replied_ms = replied ? replied_ms : elapsed_ms(&began);
            replied += n > 0 ? (size_t)n : 0;
        }
    if (n < 0)
        printf("    the read of the reply gives errno %d\n", errno);
    else if (n)
        printf("    the output did not end in %d ms, or it is too long\n", CLIENT_MS);
    return !n;
}

/* The exact bytes of a reply. Its Date is in 60 s of the clock. LINE is the body, or NULL for an empty one. */
static int answer_is(int want, const Blob *line)
{
    static const struct { int status; const char *line, *last; } known[] = {
        {200, "200 OK", ""}, {400, "400 Bad Request", ""}, {403, "403 Forbidden", ""}, {404, "404 Not Found", ""},
        {405, "405 Method Not Allowed", "Allow: POST\r\n"}, {408, "408 Request Timeout", ""},
        {409, "409 Conflict", ""}, {411, "411 Length Required", ""}, {413, "413 Content Too Large", ""},
        {415, "415 Unsupported Media Type", ""}, {422, "422 Unprocessable Content", ""},
        {431, "431 Request Header Fields Too Large", ""}, {500, "500 Internal Server Error", ""},
        {505, "505 HTTP Version Not Supported", ""}
    };
    const char *const type = line ? "Content-Type: application/json\r\n" : "";
    const int size = line ? (int)line->n : 0;
    const time_t now = time(NULL);
    char text[HEAD_SHOWN], date[30];
    struct tm parts;
    time_t t;
    size_t i = 0;
    int n = 0;
    while (i < sizeof(known)/sizeof(*known) && known[i].status != want)
        ++i;
    need(i < sizeof(known)/sizeof(*known), "the status of a row");
    for (t = now - 60; t <= now + 60; ++t) {
        need(gmtime_r(&t, &parts) && strftime(date, sizeof(date), "%a, %d %b %Y %H:%M:%S GMT", &parts) == 29, "date");
        n = snprintf(text, sizeof(text),
                     "HTTP/1.1 %s\r\nDate: %s\r\nConnection: close\r\n%sContent-Length: %d\r\n%s\r\n%.*s",
                     known[i].line, date, type, size, known[i].last, size, line ? (const char *)line->p : "");
        need(n > 0 && (size_t)n < sizeof(text), "a reply");
        if ((size_t)n == replied && !memcmp(text, reply, replied))
            return 1;
    }
    printf("    the reply has %zu bytes, want %d: ", replied, n);
    show_bytes((const unsigned char *)reply, replied);
    printf("    want, with a Date in 60 s of now: ");
    show_bytes((const unsigned char *)text, (size_t)n);
    return 0;
}

static int reply_is(int want)
{
    return answer_is(want, NULL);
}

static int not_before(const char *what, long got, long want)
{
    if (got >= want)
        return 1;
    printf("    %s after %ld ms, want %ld or more\n", what, got, want);
    return 0;
}

/* No check began, and no record was made. */
static int nothing_checked(void)
{
    char why[200] = "";
    if (!seen->shapes && dir_same(record_dir, NULL, 0, why, sizeof(why)))
        return 1;
    printf("    the server made %u checks, want 0; the record directory: %s\n", seen->shapes, why[0] ? why : "not read");
    return 0;
}

/* The client sends one head and stays open. The reply must not wait for the body. */
static int connection_ok(const Input *in)
{
    static unsigned char p[HEAD_ROOM];
    const size_t n = input_bytes(in, p);
    int ok;
    server_start();
    send_bytes(p, n);
    ok = output_ends();
    ok = reply_is(in->want) && ok;
    close(client);
    ok = server_end() && ok;
    if (in->want != 413 || !seen->allocations)
        return ok;
    printf("    the server made %u allocations, want 0\n", seen->allocations);
    return 0;
}

/* The parts of a good head with a body of 5 bytes. An input changes the parts that its row names. */
#define ASK "POST /v1/verify HTTP/1.1\r\n"
#define HOST "Host: 127.0.0.1:8080\r\n"
#define TYPE "Content-Type: application/octet-stream\r\n"
#define COUNT "Content-Length: 5\r\n"
#define FIELDS HOST TYPE COUNT "\r\n"
#define FIRST(line) line "\r\n" FIELDS
#define WITH(line) ASK HOST line TYPE COUNT "\r\n"
#define EXPECT "Expect: 100-continue\r\n"

/* The head of a request with N bytes of body. MORE is one more field line, or an empty text. */
static void head_add(Blob *out, const char *first, const char *more, size_t n)
{
    char head[HEAD_SHOWN];
    const int k = snprintf(head, sizeof(head), "%s" HOST TYPE "%sContent-Length: %zu\r\n\r\n", first, more, n);
    need(k > 0 && (size_t)k < sizeof(head) && blob_add(out, head, (size_t)k), "a head");
}

static void hex_text(const unsigned char p[32], char out[65])
{
    unsigned i;
    for (i = 0; i < 32; ++i)
        snprintf(out + 2*i, 3, "%02x", p[i]);
}
#define HOST_OF(value) ASK "Host:" value "\r\n" TYPE COUNT "\r\n"
#define TYPE_OF(value) ASK HOST "Content-Type:" value "\r\n" COUNT "\r\n"
#define COUNT_OF(value) ASK HOST TYPE "Content-Length:" value "\r\n\r\n"
#define LONG_HEAD ASK HOST TYPE COUNT "a: "
/* The bytes and their count, so that a zero byte can be in the text. */
#define IN(text) text, sizeof(text) - 1

/* Two faults in one head: the first test in the order of docs/SESSION.md gives the answer. */
static const Input p1[] = {{IN("x\r\na: "), 431, 0, 0, 8193, ""}};
static const Input p2[] = {{IN("POST /v1/verify HTTP/2.0\r\n" HOST FIELDS), 400}};
static const Input p3[] = {{IN("POST /v1/verify HTTP/2.0\r\nOrigin: null\r\n" FIELDS), 505}};
static const Input p4[] = {{IN("POST /x HTTP/1.1\r\nOrigin: null\r\n" FIELDS), 403}};
static const Input p5[] = {{IN(FIRST("GET /x HTTP/1.1")), 404}};
static const Input p6[] = {{IN("GET /v1/verify HTTP/1.1\r\n" HOST TYPE "\r\n"), 405}};
static const Input p7[] = {{IN(ASK HOST "Content-Type: text/plain\r\n\r\n"), 411}};
static const Input p8[] = {{IN(ASK HOST "Content-Type: text/plain\r\nContent-Length: 7261597\r\n\r\n"), 413}};
static const Input p10[] = {
    {IN("POST /v1/verify HTTP/2.0\r\n" HOST TYPE COUNT COUNT "\r\n"), 400},
    {IN(ASK HOST "Origin: null\r\n" TYPE "Content-Length: +5\r\n\r\n"), 400},
    {IN("GET /x HTTP/1.1\r\n" HOST TYPE COUNT "Transfer-Encoding: chunked\r\n\r\n"), 400}
};

/* The edges of the two caps: 8192 bytes for the head, 7261596 for the body. */
static const Input e1[] = {{IN(LONG_HEAD), 0, 5, 0, 8191, "\r\n\r\n"}};
static const Input e2[] = {{IN(LONG_HEAD), 0, 5, 0, 8192, "\r\n\r\n"}};
static const Input e3[] = {{IN(LONG_HEAD), 431, 0, 0, 8193, "\r\n\r\n"}};
static const Input e4[] = {{IN(LONG_HEAD), HTTP_MORE, 0, 0, 8192, ""}};
static const Input e5[] = {{IN(COUNT_OF(" 7261596")), 0, 7261596}};
static const Input e6[] = {{IN(COUNT_OF(" 7261597")), 413}};
/* 30 digits, 2^64 + 5 and 2^32 + 5. */
static const Input e7[] = {
    {IN(COUNT_OF(" 999999999999999999999999999999")), 413},
    {IN(COUNT_OF(" 18446744073709551621")), 413},
    {IN(COUNT_OF(" 4294967301")), 413}
};
static const Input e8[] = {{IN(COUNT_OF(" 000000000000000000000000000005")), 0, 5}};

/* The strict form of a line. The good Host stays, because a head with no Host gives 400 too. */
static const Input n1[] = {{IN(WITH("a: x\n")), 400}};
static const Input n2[] = {{IN(WITH("a: x\ry\r\n")), 400}};
static const Input n3[] = {
    {IN(WITH("a: x\0y\r\n")), 400},
    {IN(WITH("a: x\001y\r\n")), 400},
    {IN(WITH("a: x\177y\r\n")), 400}
};
static const Input n4[] = {{IN(WITH("a: x\ty\r\n")), 0, 5}, {IN(WITH("a: \200\377\r\n")), 0, 5}};
static const Input n5[] = {{IN(WITH("a: x\r\n y\r\n")), 400}, {IN(WITH("a: x\r\n\ty\r\n")), 400}};
static const Input n6[] = {{IN(WITH("a : x\r\n")), 400}};
static const Input n7[] = {{IN(ASK " a: x\r\n" FIELDS), 400}};
static const Input n8[] = {{IN(WITH(": x\r\n")), 400}};
static const Input n9[] = {
    {IN(WITH("a b: x\r\n")), 400},
    {IN(WITH("a(b: x\r\n")), 400},
    {IN(WITH("a\200: x\r\n")), 400}
};
static const Input n10[] = {{IN(WITH("abc\r\n")), 400}};
static const Input n11[] = {
    {IN(FIRST("POST  /v1/verify HTTP/1.1")), 400},
    {IN(FIRST("POST /v1/verify  HTTP/1.1")), 400},
    {IN(FIRST("POST\t/v1/verify HTTP/1.1")), 400},
    {IN(FIRST("POST /v1/verify\tHTTP/1.1")), 400},
    {IN(FIRST("POST /v1/verify HTTP/1.1 ")), 400},
    {IN(FIRST("POST /v1/verify")), 400},
    {IN(FIRST("POST /v1/verify ")), 400},
    {IN(FIRST(" /v1/verify HTTP/1.1")), 400},
    {IN(FIRST("/v1/verify HTTP/1.1")), 400},
    {IN(FIRST("P(ST /v1/verify HTTP/1.1")), 400},
    {IN(FIRST("POST /v1/verify\200 HTTP/1.1")), 400},
    {IN(FIRST("POST HTTP/1.1")), 400},
    {IN(FIRST("POST  HTTP/1.1")), 400}
};
static const Input n12[] = {
    {IN("\r\n" ASK FIELDS), 0, 5},
    {IN("\r\n" LONG_HEAD), 431, 0, 0, 8193, "\r\n\r\n"}
};
static const Input n13[] = {{IN("\r\n\r\n" ASK FIELDS), 400}};

/* The version, the Host and the Origin. */
static const Input n14[] = {
    {IN(FIRST("POST /v1/verify HTTP/1.0")), 0, 5},
    {IN(FIRST("POST /v1/verify HTTP/1.9")), 0, 5}
};
static const Input n15[] = {
    {IN(FIRST("POST /v1/verify HTTP/2.0")), 505},
    {IN(FIRST("POST /v1/verify HTTP/0.9")), 505},
    {IN(FIRST("POST /v1/verify http/1.1")), 400},
    {IN(FIRST("POST /v1/verify HTTP/1.10")), 400},
    {IN(FIRST("POST /v1/verify HTTP/11.1")), 400},
    {IN(FIRST("POST /v1/verify HTTP/1")), 400}
};
static const Input n16[] = {
    {IN(ASK TYPE COUNT "\r\n"), 400},
    {IN("POST /v1/verify HTTP/1.0\r\n" TYPE COUNT "\r\n"), 400},
    {IN(ASK HOST FIELDS), 400},
    {IN(ASK HOST "hOST: 127.0.0.1:8080\r\n" TYPE COUNT "\r\n"), 400}
};
static const Input n17[] = {
    {IN(HOST_OF(" 127.0.0.1")), 403},
    {IN(HOST_OF(" 127.0.0.1:8081")), 403},
    {IN(HOST_OF(" 127.0.0.1:08080")), 403},
    {IN(HOST_OF(" 127.0.0.1:80800")), 403},
    {IN(HOST_OF(" example.com:8080")), 403},
    {IN(HOST_OF(" localhost.:8080")), 403},
    {IN(HOST_OF("")), 403}
};
static const Input n18[] = {
    {IN(ASK "hOsT: \tLocalHost:8080\t \r\n" TYPE COUNT "\r\n"), 0, 5},
    {IN(HOST_OF(" localhost:8080")), 0, 5}
};
static const Input n19[] = {
    {IN(WITH("Origin: http://127.0.0.1:8080\r\n")), 403},
    {IN(WITH("Origin: null\r\n")), 403},
    {IN(WITH("Origin:\r\n")), 403}
};

/* The target. */
static const Input n20[] = {
    {IN(FIRST("POST /v1/verify? HTTP/1.1")), 404},
    {IN(FIRST("POST /v1/verify?x=1 HTTP/1.1")), 404},
    {IN(FIRST("POST /v1/verify#a HTTP/1.1")), 404},
    {IN(FIRST("POST /v1/%76erify HTTP/1.1")), 404},
    {IN(FIRST("POST //v1/verify HTTP/1.1")), 404},
    {IN(FIRST("POST /v1/verify/ HTTP/1.1")), 404},
    {IN(FIRST("POST /V1/verify HTTP/1.1")), 404},
    {IN(FIRST("POST * HTTP/1.1")), 404},
    {IN(FIRST("POST /v1/verif HTTP/1.1")), 404}
};
static const Input n21[] = {
    {IN(FIRST("POST http://127.0.0.1:8080/v1/verify HTTP/1.1")), 0, 5},
    {IN(FIRST("POST HTTP://LOCALHOST:8080/v1/verify HTTP/1.1")), 0, 5}
};
static const Input n22[] = {
    {IN(FIRST("POST http://example.com:8080/v1/verify HTTP/1.1")), 403},
    {IN("POST http://127.0.0.1:8080/v1/verify HTTP/1.1\r\nHost: example.com:8080\r\n" TYPE COUNT "\r\n"), 403},
    {IN(FIRST("POST http://u@127.0.0.1:8080/v1/verify HTTP/1.1")), 403},
    {IN(FIRST("POST http://127.0.0.1:8080 HTTP/1.1")), 404},
    {IN(FIRST("POST https://127.0.0.1:8080/v1/verify HTTP/1.1")), 404}
};

/* The length and the type of the body, the method and the expectation. */
static const Input n23[] = {
    {IN(COUNT_OF("")), 400},
    {IN(COUNT_OF(" +5")), 400},
    {IN(COUNT_OF(" -1")), 400},
    {IN(COUNT_OF(" 0x10")), 400},
    {IN(COUNT_OF(" 5 5")), 400},
    {IN(COUNT_OF(" 42, 42")), 400},
    {IN(COUNT_OF(" 5;")), 400},
    {IN(COUNT_OF(" 5\r\nContent-Length: 5")), 400}
};
/* In octal 0005 is 5 too, but 0010 is 8. */
static const Input n24[] = {{IN(COUNT_OF(" 0")), 0, 0}, {IN(COUNT_OF(" 0005")), 0, 5}, {IN(COUNT_OF(" 0010")), 0, 10}};
static const Input n25[] = {
    {IN(WITH("Transfer-Encoding: chunked\r\n")), 400},
    {IN(WITH("Transfer-Encoding: identity\r\n")), 400},
    {IN(ASK HOST TYPE "Transfer-Encoding: chunked\r\n\r\n"), 411},
    {IN("POST /v1/verify HTTP/1.0\r\n" HOST TYPE "Transfer-Encoding: chunked\r\n\r\n"), 411}
};
static const Input n26[] = {
    {IN(TYPE_OF(" \tApplication/Octet-Stream\t ")), 0, 5},
    {IN(TYPE_OF(" application/octet-stream;")), 415},
    {IN(TYPE_OF(" application/octet-stream; a=b")), 415},
    {IN(TYPE_OF(" application/octet-streams")), 415},
    {IN(TYPE_OF(" application/octet-strea")), 415},
    {IN(TYPE_OF("")), 415},
    {IN(ASK HOST TYPE TYPE COUNT "\r\n"), 415}
};
static const Input n27[] = {
    {IN(FIRST("post /v1/verify HTTP/1.1")), 405},
    {IN(FIRST("HEAD /v1/verify HTTP/1.1")), 405},
    {IN(FIRST("PUT /v1/verify HTTP/1.1")), 405},
    {IN(FIRST("FOO /v1/verify HTTP/1.1")), 405},
    {IN(FIRST("POSTX /v1/verify HTTP/1.1")), 405},
    {IN(FIRST("POS /v1/verify HTTP/1.1")), 405}
};
static const Input n28[] = {
    {IN(WITH("Expect: 100-Continue\r\n")), 0, 5, 1},
    {IN("POST /v1/verify HTTP/1.2\r\nExpect: 100-Continue\r\n" FIELDS), 0, 5, 1},
    {IN("POST /v1/verify HTTP/1.0\r\nExpect: 100-Continue\r\n" FIELDS), 0, 5, 0},
    {IN(WITH("Expect: x\r\n")), 0, 5, 0},
    {IN(WITH("Expect: 100-continue, x\r\n")), 0, 5, 0},
    {IN(WITH(EXPECT "Expect: x\r\n")), 0, 5, 1},
    {IN(WITH("Expect: x\r\n" EXPECT)), 0, 5, 1}
};

/* One connection for each status of the HTTP layer. */
static const Input p9[] = {{IN(TYPE_OF(" text/plain")), 415}};
static const Input s400[] = {{IN(WITH("x\r\n")), 400}};
static const Input s403[] = {{IN(HOST_OF(" example.com:8080")), 403}};
static const Input s404[] = {{IN(FIRST("POST / HTTP/1.1")), 404}};
static const Input s405[] = {{IN(FIRST("GET /v1/verify HTTP/1.1")), 405}};
static const Input s411[] = {{IN(ASK HOST TYPE "\r\n"), 411}};
static const Input s413[] = {{IN(COUNT_OF(" 7261597")), 413}};
static const Input s415[] = {{IN(ASK HOST COUNT "\r\n"), 415}};
static const Input s431[] = {{IN(LONG_HEAD), 431, 0, 0, 8193, ""}};
static const Input s505[] = {{IN(FIRST("POST /v1/verify HTTP/2.0")), 505}};

/* The request did not arrive in time: 408, no check and no record. */
static int too_late(void)
{
    int ok = output_ends();
    ok = reply_is(408) && ok;
    ok = not_before("the reply came", replied_ms, REQUEST_MS) && ok;
    close(client);
    ok = server_end() && ok;
    return nothing_checked() && ok;
}

/* The client sends N bytes at once and then nothing. */
static int silence_after(const void *p, size_t n)
{
    scale = FAST;
    server_start();
    send_bytes(p, n);
    return too_late();
}

static int part_of_a_body(void)
{
    static const char part[] = ASK FIELDS "abcd";
    return silence_after(part, sizeof(part) - 1);
}

static int no_byte(void)
{
    return silence_after("", 0);
}

/* The process pauses after it computes the wait. A complete request is ready
   on its return, so there need be no second wait before the check. */
static int late_input(void)
{
    int ok;
    pause_at_wait = 31;
    server_start();
    send_bytes(good.p, good.n);
    ok = output_ends();
    ok = reply_is(408) && ok;
    close(client);
    ok = server_end() && ok;
    return nothing_checked() && ok;
}

static int all_but_one_byte(void)
{
    return silence_after(good.p, good.n - 1);
}

/* Each byte comes before the end of a new limit. With one limit the server reads about 30 bytes. */
static int slow_head(void)
{
    static const char head[] = ASK FIELDS;
    struct pollfd input = {-1, POLLIN, 0};
    size_t i;
    int ok;
    scale = FAST;
    server_start();
    input.fd = client;
    for (i = 0; i < SLOW_BYTES && !poll(&input, 1, SLOW_MS) && send_bytes(head + i, 1); ++i)
        ;
    ok = too_late();
    if (seen->arrived < SLOW_CAP)
        return ok;
    printf("    the server read %zu bytes, want less than %d\n", seen->arrived, SLOW_CAP);
    return 0;
}

/* The head and the body each come in less than the limit, but not the two together. */
static int two_pauses(void)
{
    const struct timespec second = {1, 0};
    struct pollfd input = {-1, POLLIN, 0};
    int early, ok;
    scale = FAST;
    server_start();
    input.fd = client;
    nanosleep(&second, NULL);
    send_bytes(good.p, good_head);
    nanosleep(&second, NULL);
    early = poll(&input, 1, 0) > 0;
    send_bytes(good.p + good_head, good.n - good_head);
    ok = too_late();
    if (!early)
        printf("    no reply was there before the body\n");
    return ok && early;
}

/* The client reads the reply and stays open, so the limit of the discard ends the connection. */
static int silent_client(void)
{
    int ok;
    server_start();
    send_bytes(s400[0].head, s400[0].n);
    ok = output_ends();
    ok = reply_is(400) && ok;
    ok = server_end() && ok;
    ok = not_before("the server closed", seen->ms, CLOSE_MS) && ok;
    close(client);
    return ok;
}

/* The server has input at each wait, also when it reads faster than the client writes. When it closes, bytes
   can be there that it did not read. So the client can get an error after the reply, and only the bytes of the
   reply count. */
static int endless_client(void)
{
    static const char block[1024];
    int ok;
    endless_input = 1;
    server_start();
    send_bytes(s400[0].head, s400[0].n);
    while (send_bytes(block, sizeof(block)))
        ;
    ok = server_end();
    output_ends();
    ok = reply_is(400) && ok;
    ok = not_before("the server closed", seen->ms, FLOOD_MS) && ok;
    close(client);
    return ok;
}

static int blocked_output(void)
{
    int ok;
    no_output = 1;
    server_start();
    send_bytes(s400[0].head, s400[0].n);
    ok = output_ends();
    ok = server_end() && ok;
    ok = not_before("the server closed", seen->ms, CLOSE_MS) && ok;
    close(client);
    if (replied)
        printf("    %zu bytes came, want 0\n", replied);
    return ok && !replied;
}

/* The client closes after N bytes of the good request. The second time it closes only its output, so that it
   can see a reply. */
static int no_reply_after(size_t n)
{
    int half, ok = 1;
    for (half = 0; half < 2; ++half) {
        server_start();
        send_bytes(good.p, n);
        if (half) {
            need(!shutdown(client, SHUT_WR) || errno == ENOTCONN, "shutdown");
            ok = output_ends() && ok;
        }
        close(client);
        ok = server_end() && ok;
        ok = nothing_checked() && ok;
        if (!seen->writes && !replied)
            continue;
        printf("    %s after %zu bytes: %u writes, want 0; the reply: ", half ? "the output closed" : "closed", n,
               seen->writes);
        show_bytes((const unsigned char *)reply, replied);
        ok = 0;
    }
    return ok;
}

static int closed_with_no_byte(void)
{
    return no_reply_after(0);
}

/* After the first line without its CR LF, and one byte before the end of the head. */
static int closed_in_the_head(void)
{
    const int line = no_reply_after(sizeof(ASK) - 3);
    return no_reply_after(good_head - 1) && line;
}

static int closed_after_the_head(void)
{
    return no_reply_after(good_head);
}

static int closed_before_the_last_byte(void)
{
    return no_reply_after(good.n - 1);
}

/* The record directory: empty, with the record of A, absent, or with the records of A and B. */
enum { NO_RECORD, RECORD_A, NO_DIR, RECORDS_AB };

static void dir_set(int state)
{
    int dir;
    need(!unlink(record_path) || errno == ENOENT, "record directory");
    server_dir = state == NO_DIR ? absent_dir : record_dir;
    if (state != RECORD_A)
        return;
    dir = open(record_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    need(dir >= 0 && file_make(dir, record_name, &record_a, 0600) && !close(dir), "record directory");
}

static int dir_is(int state)
{
    static const char *const names[] = {"no record", "the record of A", "no record", "the records of A and B"};
    static const unsigned counts[] = {0, 1, 0, 2};
    const DirFile files[] = {{record_name, &record_a, 0600}, {linked_name, &record_b, 0600}};
    char why[200] = "";
    if (dir_same(record_dir, files, counts[state], why, sizeof(why)) && path_absent(absent_dir))
        return 1;
    printf("    the record directory, want %s: %s\n", names[state], why[0] ? why : "the absent one is there");
    return 0;
}

/* The line of the command. It comes from docs/SESSION.md and the fixtures, never from reply_text. It is the first
   use of a STATEMENT of N bytes. */
static void accepted_line(Blob *out, const unsigned char *statement, size_t n, unsigned links)
{
    unsigned char digest[32];
    char run[65], session[65], text[HEAD_SHOWN];
    int k;
    digest_of(statement, n, digest);
    hex_text(digest, session);
    hex_text(statement + RUN_AT, run);
    k = snprintf(text, sizeof(text), "{\"schema\":\"kiln-verify-v1\",\"result\":\"Accepted\",\"run\":\"%s\","
                 "\"session\":\"%s\",\"record\":\"FirstUse\",\"links\":%u}\n", run, session, links);
    need(k > 0 && (size_t)k < sizeof(text) && text_add(out, text), "a line");
}

/* The same for a refusal. With no CODE it is the first use of A. */
static void verdict_line(Blob *out, const char *code, const char *detail)
{
    if (code)
        need(refusal_line(out, code, detail), "a line");
    else
        accepted_line(out, good.p + good_head + 4, good_statement, 0);
}

static void pause_ms(long ms)
{
    const struct timespec step = {ms/1000, ms%1000*1000000};
    nanosleep(&step, NULL);
}

/* The server reads after the end of its output, so it takes one byte more. */
static int byte_taken(void)
{
    pause_ms(SLOW_MS);
    if (write(client, "x", 1) == 1)
        return 1;
    printf("    the write after the reply gives errno %d\n", errno);
    return 0;
}

/* The reply has this line, or an empty body for NULL, and the output ends. LAST: the client then writes one byte. */
static int answer_comes(int want, const Blob *line, int last)
{
    int ok = output_ends();
    ok = answer_is(want, line) && ok;
    ok = (!last || byte_taken()) && ok;
    close(client);
    return server_end() && ok;
}

static int verdict_comes(int want, const char *code, const char *detail, int after, int last)
{
    Blob line = {NULL, 0};
    int ok;
    verdict_line(&line, code, detail);
    ok = answer_comes(want, &line, last);
    blob_free(&line);
    return dir_is(after) && ok;
}

/* 200, one check and one record. */
static int accepted(void)
{
    const int ok = verdict_comes(200, NULL, NULL, RECORD_A, 0);
    if (seen->sessions == 1)
        return ok;
    printf("    the server made %u checks, want 1\n", seen->sessions);
    return 0;
}

typedef struct { const Blob *request; int want; const char *code, *detail; int before, after; } Verdict;
static const Verdict verdicts[] = {
    {&good, 200, NULL, NULL, NO_RECORD, RECORD_A},
    {&good, 409, "SESSION_REPLAY", NULL, RECORD_A, RECORD_A},
    {&wrong, 422, "SESSION_PROOF", "AIR_CONSTRAINT", NO_RECORD, NO_RECORD},
    {&good, 500, "SESSION_RECORD", NULL, NO_DIR, NO_DIR}
};

static int verdict_ok(const Verdict *v, int last)
{
    dir_set(v->before);
    server_start();
    send_bytes(v->request->p, v->request->n);
    return verdict_comes(v->want, v->code, v->detail, v->after, last);
}

static int first_use(void)
{
    return verdict_ok(verdicts, 0);
}

static int second_use(void)
{
    return verdict_ok(verdicts + 1, 0);
}

static int wrong_proof(void)
{
    return verdict_ok(verdicts + 2, 0);
}

static int no_directory(void)
{
    return verdict_ok(verdicts + 3, 0);
}

/* After each kind of reply the client can write. All five run also after a failure. */
static int byte_after_the_reply(void)
{
    size_t i;
    int ok;
    server_start();
    send_bytes(s400[0].head, s400[0].n);
    ok = answer_comes(400, NULL, 1);
    for (i = 0; i < sizeof(verdicts)/sizeof(*verdicts); ++i)
        ok = verdict_ok(verdicts + i, 1) && ok;
    return ok;
}

/* A body of N bytes: the length word, or as many of its bytes as fit, and then zero bytes. */
typedef struct { size_t n; uint32_t word; const char *code; } Zeros;

static int zeros_refused(const Zeros *z)
{
    unsigned char word[4];
    Blob request = {NULL, 0};
    size_t at;
    int ok;
    zk_word(word, z->word);
    head_add(&request, ASK, "", z->n);
    at = request.n;
    need(blob_fill(&request, 0, z->n), "a body");
    memcpy(request.p + at, word, z->n < sizeof(word) ? z->n : sizeof(word));
    server_start();
    send_bytes(request.p, request.n);
    blob_free(&request);
    ok = verdict_comes(422, z->code, NULL, NO_RECORD, 0);
    ok = nothing_checked() && ok;
    if (!ok)
        printf("    for a body of %zu bytes with the word %u\n", z->n, (unsigned)z->word);
    return ok;
}

static int no_length_word(void)
{
    static const Zeros z[] = {
        {0, 0, "SESSION_LENGTH"}, {1, 0, "SESSION_LENGTH"}, {2, 0, "SESSION_LENGTH"}, {3, 0, "SESSION_LENGTH"},
        /* 32 is in the first byte. A word from these bodies asks for a statement after the body. */
        {1, 32, "SESSION_LENGTH"}, {2, 32, "SESSION_LENGTH"}, {3, 32, "SESSION_LENGTH"}
    };
    size_t i;
    int ok = 1;
    for (i = 0; i < sizeof(z)/sizeof(*z); ++i)
        ok = zeros_refused(z + i) && ok;
    return ok;
}

static int statement_cap(void)
{
    static const Zeros z[] = {{4 + 33688, 33688, "SESSION_FORMAT"}, {4 + 33689, 33689, "SESSION_LENGTH"}};
    const int ok = zeros_refused(z);
    return zeros_refused(z + 1) && ok;
}

static int statement_over_the_rest(void)
{
    static const Zeros z[] = {
        {16, 13, "SESSION_LENGTH"}, {16, 4294967295U, "SESSION_LENGTH"}, {4, 0, "SESSION_LENGTH"}
    };
    size_t i;
    int ok = 1;
    for (i = 0; i < sizeof(z)/sizeof(*z); ++i)
        ok = zeros_refused(z + i) && ok;
    return ok;
}

static int longest_body(void)
{
    static const Zeros z = {7261596, 33688, "SESSION_FORMAT"};
    return zeros_refused(&z);
}

/* One byte for each write and for each read. */
static int one_byte_parts(void)
{
    size_t i;
    short_input = 1;
    server_start();
    for (i = 0; i < good.n; ++i)
        send_bytes(good.p + i, 1);
    return accepted();
}

/* One CR LF before the request, and a pause at each border. */
static int parts_with_pauses(void)
{
    const size_t body = 2 + good_head;
    const size_t cuts[] = {
        2, 5, 2 + sizeof(ASK HOST) - 2, body - 1, body, body + 2, body + 4, body + 4 + good_statement, good.n + 1,
        good.n + 2
    };
    Blob request = {NULL, 0};
    size_t i, at = 0;
    need(text_add(&request, "\r\n") && blob_add(&request, good.p, good.n), "a request");
    server_start();
    for (i = 0; i < sizeof(cuts)/sizeof(*cuts); ++i) {
        send_bytes(request.p + at, cuts[i] - at);
        at = cuts[i];
        pause_ms(SLOW_MS);
    }
    blob_free(&request);
    return accepted();
}

static int two_requests(void)
{
    Blob request = {NULL, 0};
    need(blob_add(&request, good.p, good.n) && blob_add(&request, good.p, good.n), "a request");
    server_start();
    send_bytes(request.p, request.n);
    blob_free(&request);
    return accepted();
}

static int good_accepted(void)
{
    server_start();
    send_bytes(good.p, good.n);
    return accepted();
}

static int short_writes(void)
{
    int ok;
    short_output = 1;
    ok = good_accepted();
    if (seen->writes == replied + 2)
        return ok;
    printf("    the server made %u writes, want %zu\n", seen->writes, replied + 2);
    return 0;
}

static int read_faults(void)
{
    int ok;
    bad_input = 1;
    ok = good_accepted();
    if (seen->faults == 2)
        return ok;
    printf("    the server saw %u faults of a read, want 2\n", seen->faults);
    return 0;
}

/* The next bytes of the server are exactly those of 100. */
static int hundred_comes(void)
{
    static const char want[] = "HTTP/1.1 100 Continue\r\n\r\n";
    struct pollfd input = {client, POLLIN, 0};
    char got[sizeof(want) - 1];
    size_t n = 0;
    ssize_t k = 1;
    while (k > 0 && n < sizeof(got) && poll(&input, 1, LONG_MS) > 0) {
        k = read(client, got + n, sizeof(got) - n);
        n += k > 0 ? (size_t)k : 0;
    }
    if (n == sizeof(got) && !memcmp(got, want, n))
        return 1;
    printf("    the 100 has %zu bytes, want %zu: ", n, sizeof(got));
    show_bytes((const unsigned char *)got, n);
    return 0;
}

/* The good request with Expect. HERE bytes of the body come with the head. The others come after the 100 if
   HUNDRED is 1, else after a pause, and then no 100 is correct. */
static int expect_ok(const char *first, size_t here, int hundred)
{
    Blob request = {NULL, 0};
    size_t cut;
    int ok = 1;
    head_add(&request, first, EXPECT, good.n - good_head);
    cut = request.n + here;
    need(blob_add(&request, good.p + good_head, good.n - good_head), "a request");
    server_start();
    send_bytes(request.p, cut);
    if (hundred)
        ok = hundred_comes();
    else
        pause_ms(SHORT_MS);
    send_bytes(request.p + cut, request.n - cut);
    blob_free(&request);
    return accepted() && ok;
}

static int hundred_then_body(void)
{
    return expect_ok(ASK, 0, 1);
}

static int expect_with_no_body(void)
{
    Blob request = {NULL, 0};
    head_add(&request, ASK, EXPECT, 0);
    server_start();
    send_bytes(request.p, request.n);
    blob_free(&request);
    return verdict_comes(422, "SESSION_LENGTH", NULL, NO_RECORD, 0);
}

static int expect_with_one_byte(void)
{
    return expect_ok(ASK, 1, 0);
}

static int expect_in_1_0(void)
{
    return expect_ok("POST /v1/verify HTTP/1.0\r\n", 0, 0);
}

static const Input c5[] = {
    {IN("GET /v1/verify HTTP/1.1\r\n" EXPECT FIELDS), 405},
    {IN(ASK EXPECT HOST TYPE "Content-Length: 7261597\r\n\r\n"), 413},
    {IN(ASK EXPECT HOST "Content-Type: text/plain\r\n" COUNT "\r\n"), 415},
    {IN(WITH(EXPECT "Origin: null\r\n")), 403}
};

static int slow_check_ok(void)
{
    scale = FAST;
    slow_check = CHECK_S;
    return good_accepted();
}

static int output_closed_after_the_body(void)
{
    server_start();
    send_bytes(good.p, good.n);
    shutdown(client, SHUT_WR);
    return accepted();
}

/* No memory in air_shape, in step 7, for the work of the check and for the body, each one alone. */
static int no_memory(void)
{
    static const char *const places[] = {"air_shape", "step 7", "calloc", "malloc"};
    int i, one, ok = 1;
    for (i = 0; i < 4; ++i) {
        once_shape = i == 0 ? AIR_MEMORY : AIR_OK;
        once_check = i == 1 ? AIR_MEMORY : AIR_OK;
        no_work = i == 2;
        no_body = i == 3;
        dir_set(NO_RECORD);
        server_start();
        send_bytes(good.p, good.n);
        one = answer_comes(500, NULL, 0);
        one = dir_is(NO_RECORD) && one;
        if (!one)
            printf("    for no memory in %s\n", places[i]);
        ok = one && ok;
    }
    return ok;
}

/* Start the command: langc, or its main in a process of the test, which has the hooks. The process has a time
   limit of its own, and the signals are those of a new process. */
static void command_start(char **argv, int inside)
{
    char *env[] = {NULL};
    int out[2], err[2], argc = 0;
    need(!pipe(out) && !pipe(err), "pipe");
    streams[0] = out[0];
    streams[1] = err[0];
    if (output_closed) {
        need(!close(out[0]), "pipe");
        streams[0] = open("/dev/null", O_RDONLY | O_CLOEXEC);
        need(streams[0] >= 0, "/dev/null");
    }
    memset(seen, 0, sizeof(*seen));
    memset(texts, 0, sizeof(texts));
    memset(used, 0, sizeof(used));
    url[0] = 0;
    while (argv[argc])
        ++argc;
    fflush(stdout);
    end_in(&began, 0);
    server = fork();
    need(server >= 0, "langc");
    if (!server) {
        const struct rlimit few = {FILES, FILES};
        alarm(LIMIT);
        signal(SIGPIPE, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        signal(SIGUSR1, SIG_DFL);
        if (dup2(out[1], 1) == 1 && dup2(err[1], 2) == 2 && !close(out[1]) && !close(err[1]) && !close(streams[0])
            && !close(streams[1]) && !sigprocmask(SIG_SETMASK, &open_mask, NULL)
            && (!few_files || !setrlimit(RLIMIT_NOFILE, &few))) {
            if (inside)
                _exit(kiln_main(argc, argv));
            execve(langc, argv, env);
        }
        _exit(127);
    }
    need(!close(out[1]) && !close(err[1]), "pipe");
}

/* Read the output (0) or the messages (1) of the command: its first line, or all up to its end. */
static void text_read(int i, int line)
{
    struct pollfd input = {streams[i], POLLIN, 0};
    ssize_t k = 1;
    while (k > 0 && used[i] < sizeof(texts[i]) - 1
           && !(line && (strchr(texts[i], '\n') || elapsed_ms(&began) >= CLIENT_MS)))
        if (poll(&input, 1, SLOW_MS) > 0) {
            k = read(streams[i], texts[i] + used[i], sizeof(texts[i]) - 1 - used[i]);
            used[i] += k > 0 ? (size_t)k : 0;
        }
}

/* The command ends with the exit CODE, or by the signal NUMBER if this is not 0. Its output is the URL line and
   nothing more, or empty if no URL line came. A MESSAGE with no LF is only the start of the text. */
static int command_ends(int code, int number, const char *message)
{
    static const char *const names[] = {"output", "messages"};
    const char *const want[] = {url, message};
    size_t n;
    int status = 0, ok = 0, i;
    pid_t got;
    while (!(got = waitpid(server, &status, WNOHANG)) && elapsed_ms(&began) < command_ms)
        pause_ms(STEP_MS);
    need(got >= 0, "langc");
    if (!got) {
        kill(server, SIGKILL);
        need(waitpid(server, NULL, 0) == server, "langc");
        printf("    the command did not end in %ld ms\n", command_ms);
    } else if (number ? WIFSIGNALED(status) && WTERMSIG(status) == number
                      : WIFEXITED(status) && WEXITSTATUS(status) == code)
        ok = 1;
    else
        printf("    the command has the wait status %d, want %s %d\n", status, number ? "signal" : "exit",
               number ? number : code);
    for (i = 0; i < 2; ++i) {
        text_read(i, 0);
        need(!close(streams[i]), "pipe");
        n = strlen(want[i]);
        if (used[i] >= n && !memcmp(texts[i], want[i], n) && (used[i] == n || (n && want[i][n - 1] != '\n')))
            continue;
        ok = 0;
        printf("    the %s: ", names[i]);
        show_bytes((const unsigned char *)texts[i], used[i]);
        printf("    want: ");
        show_bytes((const unsigned char *)want[i], n);
    }
    return ok;
}

static int interrupted_end(void)
{
    need(!kill(server, SIGINT), "SIGINT");
    return command_ends(130, 0, "");
}

/* Start `serve PORT` and read the URL line. With no good URL line the command ends here. */
static int serve_start(const char *port, int inside)
{
    char *argv[] = {langc, "--record", (char *)server_dir, "serve", (char *)port, NULL};
    command_start(argv, inside);
    text_read(0, 1);
    bound_port = 0;
    sscanf(texts[0], "http://127.0.0.1:%5u", &bound_port);
    snprintf(url, sizeof(url), "http://127.0.0.1:%u/v1/verify\n", bound_port);
    if (bound_port && bound_port <= 65535 && !strcmp(texts[0], url))
        return 1;
    url[0] = 0;
    printf("    no URL line with a port of 1 to 65535 came\n");
    interrupted_end();
    return 0;
}

/* A new connection, and the start of its time. After a fault the reply shows the result. */
static void client_open(void)
{
    struct sockaddr_in to;
    memset(&to, 0, sizeof(to));
    to.sin_family = AF_INET;
    to.sin_port = htons((uint16_t)bound_port);
    to.sin_addr.s_addr = htonl(0x7f000001);
    replied = 0;
    end_in(&began, 0);
    client = socket(AF_INET, SOCK_STREAM, 0);
    need(client >= 0, "a client");
    if (connect(client, (const struct sockaddr *)&to, sizeof(to)))
        printf("    connect gives errno %d\n", errno);
    need(!fcntl(client, F_SETFL, O_NONBLOCK), "a client");
}

/* Send N bytes of a request that has HOST, with the port of the server in its place. The result is their count. */
static size_t send_request(const void *from, size_t n)
{
    static const char host[] = "Host: 127.0.0.1:";
    const unsigned char *p = from;
    const size_t name = sizeof(host) - 1, digits = 4;
    Blob request = {NULL, 0};
    char text[12];
    size_t at = 0, sent;
    while (at + name + digits < n && memcmp(p + at, host, name))
        ++at;
    need(at + name + digits < n, "a Host");
    at += name;
    snprintf(text, sizeof(text), "%u", bound_port);
    need(blob_add(&request, p, at) && text_add(&request, text)
         && blob_add(&request, p + at + digits, n - at - digits), "a request");
    sent = request.n;
    send_bytes(request.p, sent);
    blob_free(&request);
    return sent;
}

/* The server read N bytes, so it waits for more. */
static int arrives(size_t n)
{
    while (seen->arrived < n && elapsed_ms(&began) < CLIENT_MS)
        pause_ms(STEP_MS);
    if (seen->arrived == n)
        return 1;
    printf("    the server read %zu bytes, want %zu\n", seen->arrived, n);
    return 0;
}

/* The output ends, and no byte of a reply came. */
static int silence(void)
{
    const int ended = output_ends();
    close(client);
    if (!replied)
        return ended;
    printf("    a reply came: ");
    show_bytes((const unsigned char *)reply, replied);
    return 0;
}

/* The exact reply to the open client, and the end of the output. LINE is NULL for an empty body. */
static int reply_ends(int want, const Blob *line)
{
    int ok = output_ends();
    ok = answer_is(want, line) && ok;
    close(client);
    return ok;
}

/* The same with the line of a verdict. CODE is as for verdict_line. */
static int verdict_ends(int want, const char *code)
{
    Blob line = {NULL, 0};
    int ok;
    verdict_line(&line, code, NULL);
    ok = reply_ends(want, &line);
    blob_free(&line);
    return ok;
}

/* One connection and its exact reply. */
static int exchange(const void *p, size_t n, int want, const Blob *line)
{
    client_open();
    send_request(p, n);
    return reply_ends(want, line);
}

static int verdict_exchange(const void *p, size_t n, int want, const char *code)
{
    client_open();
    send_request(p, n);
    return verdict_ends(want, code);
}

/* A good head with no body. The check refuses it. */
static int empty_refused(void)
{
    static const char empty[] = COUNT_OF(" 0");
    return verdict_exchange(empty, sizeof(empty) - 1, 422, "SESSION_LENGTH");
}

/* All forms run, also after a failure. */
static int usage_errors(void)
{
    static const char *const ports[] = {"", "+1", "-1", " 80", "080", "00", "8a", "65536", "100000"};
    char *none[] = {langc, "--record", record_dir, "serve", NULL};
    char *two[] = {langc, "--record", record_dir, "serve", "0", "0", NULL};
    char *no_record[] = {langc, "serve", "0", NULL};
    char *one[] = {langc, "--record", record_dir, "serve", NULL, NULL};
    char **const forms[] = {none, two, no_record};
    size_t i;
    int form, ok = 1;
    command_ms = USAGE_MS;
    for (i = 0; i < 3 + sizeof(ports)/sizeof(*ports); ++i) {
        one[4] = i < 3 ? NULL : (char *)ports[i - 3];
        command_start(i < 3 ? forms[i] : one, 0);
        form = command_ends(2, 0, "usage: langc ");
        if (!form)
            printf("    for the form %zu, PORT \"%s\"\n", i, i < 3 ? "" : ports[i - 3]);
        ok = form && ok;
    }
    return ok;
}

static const char get_root[] = "GET / HTTP/1.1\r\n" FIELDS;

static int free_port(void)
{
    int ok;
    if (!serve_start("0", 0))
        return 0;
    ok = exchange(get_root, sizeof(get_root) - 1, 404, NULL);
    return interrupted_end() && ok;
}

/* `serve PORT` cannot listen: one message, no URL line and exit 2. */
static int listen_refused(const char *port)
{
    char message[100];
    char *argv[] = {langc, "--record", record_dir, "serve", (char *)port, NULL};
    snprintf(message, sizeof(message), "langc: IO: 0:0: cannot listen on 127.0.0.1:%s; use a free port or 0\n", port);
    command_start(argv, 0);
    return command_ends(2, 0, message);
}

static int port_in_use(void)
{
    struct sockaddr_in at;
    socklen_t size = sizeof(at);
    char port[12];
    const int listener = socket(AF_INET, SOCK_STREAM, 0);
    int ok;
    memset(&at, 0, sizeof(at));
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(0x7f000001);
    need(listener >= 0 && !bind(listener, (const struct sockaddr *)&at, sizeof(at)) && !listen(listener, 1)
         && !getsockname(listener, (struct sockaddr *)&at, &size), "a listener");
    snprintf(port, sizeof(port), "%u", (unsigned)ntohs(at.sin_port));
    ok = listen_refused(port);
    close(listener);
    return ok;
}

/* The wait takes only a descriptor below FD_SETSIZE, and a new one gets the lowest free number. The command gets the
   open descriptors of this process. In the first start the listener is over the limit. In the second one it gets the
   number 3, and only the next connection is over the limit. */
static int no_low_descriptor(void)
{
    struct rlimit files;
    const int null = open("/dev/null", O_RDONLY);
    int i, listener, connection;
    need(null >= 0 && !getrlimit(RLIMIT_NOFILE, &files), "/dev/null");
    files.rlim_cur = LAST_FILE + FILES;
    need(!setrlimit(RLIMIT_NOFILE, &files), "the limit of the descriptors");
    for (i = 3; i <= LAST_FILE; ++i)
        need(dup2(null, i) == i, "a descriptor");
    command_ms = USAGE_MS;
    listener = listen_refused("0");
    if (!listener)
        printf("    for a listener over the limit\n");
    need(!close(3), "a descriptor");
    for (i = FD_SETSIZE; i <= LAST_FILE; ++i)
        need(!close(i), "a descriptor");
    connection = listen_refused("0");
    if (!connection)
        printf("    for a connection over the limit\n");
    return listener && connection;
}

/* The server ends its output first, so its side of the old connection keeps the port. */
static int same_port_again(void)
{
    char port[12];
    int ok;
    if (!serve_start("0", 0))
        return 0;
    snprintf(port, sizeof(port), "%u", bound_port);
    ok = exchange(get_root, sizeof(get_root) - 1, 404, NULL);
    ok = interrupted_end() && ok;
    if (!serve_start(port, 0))
        return 0;
    if (strtoul(port, NULL, 10) != bound_port) {
        printf("    the second port is %u, want %s\n", bound_port, port);
        ok = 0;
    }
    return interrupted_end() && ok;
}

static int output_with_no_reader(void)
{
    char *argv[] = {langc, "--record", record_dir, "serve", "0", NULL};
    output_closed = 1;
    command_start(argv, 0);
    return command_ends(2, 0, "");
}

static int loopback_only(void)
{
    if (!serve_start("0", 1))
        return 0;
    if (seen->address == 0x7f000001)
        return interrupted_end();
    printf("    bind got the address %08x, want 7f000001\n", (unsigned)seen->address);
    interrupted_end();
    return 0;
}

static int absent_directory(void)
{
    int ok;
    dir_set(NO_DIR);
    if (!serve_start("0", 0))
        return 0;
    ok = empty_refused();
    ok = verdict_exchange(good.p, good.n, 500, "SESSION_RECORD") && ok;
    ok = interrupted_end() && ok;
    return dir_is(NO_DIR) && ok;
}

/* The first allocation fails, for the body or for the work of the check. Each one has a new server. */
static int memory_fault(int work)
{
    int ok;
    dir_set(NO_RECORD);
    no_body = !work;
    no_work = work;
    if (!serve_start("0", 1))
        return 0;
    ok = exchange(good.p, good.n, 500, NULL);
    ok = dir_is(NO_RECORD) && ok;
    ok = verdict_exchange(good.p, good.n, 200, NULL) && ok;
    ok = interrupted_end() && ok;
    return dir_is(RECORD_A) && ok;
}

static int memory_faults(void)
{
    const int body = memory_fault(0);
    return memory_fault(1) && body;
}

static int interrupt_with_no_client(void)
{
    return serve_start("0", 1) && interrupted_end();
}

/* The client sends N bytes of the good request. SIGINT then ends the server with no reply and no check. */
static int interrupt_after(size_t n)
{
    int ok;
    if (!serve_start("0", 1))
        return 0;
    client_open();
    ok = arrives(send_request(good.p, n));
    ok = interrupted_end() && ok;
    ok = silence() && ok;
    return nothing_checked() && ok;
}

static int interrupt_in_the_head(void)
{
    return interrupt_after(good_head - 1);
}

static int interrupt_in_the_body(void)
{
    return interrupt_after(good.n - 1);
}

/* The client has the full reply and stays open. SIGINT ends the discard before its limit. */
static int interrupt_in_the_discard(void)
{
    long ms;
    int ok;
    if (!serve_start("0", 1))
        return 0;
    client_open();
    send_request(get_root, sizeof(get_root) - 1);
    ok = output_ends();
    ok = reply_is(404) && ok;
    ok = interrupted_end() && ok;
    ms = elapsed_ms(&began) - replied_ms;
    close(client);
    if (ms < CLOSE_MS)
        return ok;
    printf("    the server ended %ld ms after the reply, want less than %d\n", ms, CLOSE_MS);
    return 0;
}

/* The signal comes in step 7. For SIGINT the exit is 130, and SIGTERM has its default action. */
static int signal_in_check(int number)
{
    int ok;
    check_signal = number;
    if (!serve_start("0", 1))
        return 0;
    client_open();
    send_request(good.p, good.n);
    ok = silence();
    ok = command_ends(130, number == SIGINT ? 0 : number, "") && ok;
    ok = dir_is(NO_RECORD) && ok;
    if (seen->sessions == 1)
        return ok;
    printf("    the server made %u checks, want 1\n", seen->sessions);
    return 0;
}

static int interrupt_in_the_check(void)
{
    return signal_in_check(SIGINT);
}

static int interrupt_in_the_reply(void)
{
    int ok;
    interrupt_output = 1;
    if (!serve_start("0", 1))
        return 0;
    ok = verdict_exchange(good.p, good.n, 200, NULL);
    ok = command_ends(130, 0, "") && ok;
    return dir_is(RECORD_A) && ok;
}

static int interrupt_after_the_100(void)
{
    Blob request = {NULL, 0};
    int ok;
    if (!serve_start("0", 1))
        return 0;
    head_add(&request, ASK, EXPECT, good.n - good_head);
    client_open();
    send_request(request.p, request.n);
    blob_free(&request);
    ok = hundred_comes();
    ok = interrupted_end() && ok;
    ok = silence() && ok;
    return nothing_checked() && ok;
}

/* The end of the server can reset the second client in the queue, so only the bytes of its reply count. */
static int interrupt_with_a_queue(void)
{
    int first, ok;
    if (!serve_start("0", 1))
        return 0;
    client_open();
    ok = arrives(send_request(good.p, good_head - 1));
    first = client;
    client_open();
    send_request(good.p, good.n);
    ok = interrupted_end() && ok;
    silence();
    ok = !replied && ok;
    client = first;
    replied = 0;
    ok = silence() && ok;
    return nothing_checked() && ok;
}

static int terminated(void)
{
    int waiting = 0;
    if (serve_start("0", 1)) {
        need(!kill(server, SIGTERM), "SIGTERM");
        waiting = command_ends(0, SIGTERM, "");
    }
    return signal_in_check(SIGTERM) && waiting;
}

/* One fault for each status. The Host is good, because it gets the port of the server. */
static const Input w403[] = {{IN(WITH("Origin: null\r\n")), 403}};
static const Input *const each_fault[] = {s400, w403, s404, s405, s411, s413, s415, s431, s505};

static int request_after_each_fault(void)
{
    static unsigned char p[HEAD_ROOM];
    size_t i;
    int one, ok = 1;
    if (!serve_start("0", 1))
        return 0;
    for (i = 0; i < sizeof(each_fault)/sizeof(*each_fault); ++i) {
        one = exchange(p, input_bytes(each_fault[i], p), each_fault[i]->want, NULL);
        one = empty_refused() && one;
        if (!one)
            printf("    for the status %d\n", each_fault[i]->want);
        ok = one && ok;
    }
    return interrupted_end() && ok;
}

static int request_after_a_late_one(void)
{
    int ok;
    scale = FAST;
    if (!serve_start("0", 1))
        return 0;
    client_open();
    ok = reply_ends(408, NULL);
    ok = not_before("the reply came", replied_ms, REQUEST_MS) && ok;
    ok = verdict_exchange(good.p, good.n, 200, NULL) && ok;
    ok = interrupted_end() && ok;
    return dir_is(RECORD_A) && ok;
}

/* Close the client, or reset the connection. After a fault the row shows the result. */
static void client_close(int reset)
{
    const struct linger now = {1, 0};
    if (reset && setsockopt(client, SOL_SOCKET, SO_LINGER, &now, sizeof(now)))
        printf("    a reset gives errno %d\n", errno);
    close(client);
}

/* The client leaves after N bytes of the good request, when the server waits for more. */
static int client_leaves(size_t n, int reset)
{
    const size_t before = seen->arrived;
    int ok;
    client_open();
    ok = arrives(before + send_request(good.p, n));
    client_close(reset);
    return ok;
}

static int request_after_lost_clients(void)
{
    int ok;
    if (!serve_start("0", 1))
        return 0;
    ok = client_leaves(good_head - 1, 0);
    ok = client_leaves(good.n - 1, 0) && ok;
    ok = client_leaves(good.n - 1, 1) && ok;
    ok = verdict_exchange(good.p, good.n, 200, NULL) && ok;
    ok = interrupted_end() && ok;
    if (seen->resets == 1)
        return dir_is(RECORD_A) && ok;
    printf("    %u reads of the server gave ECONNRESET, want 1\n", seen->resets);
    return 0;
}

/* The last request has no link, so a link that stays from the request before it gives a different code. */
static int replay_then_links(void)
{
    Blob line = {NULL, 0};
    int ok;
    if (!serve_start("0", 1))
        return 0;
    ok = verdict_exchange(good.p, good.n, 200, NULL);
    ok = verdict_exchange(good.p, good.n, 409, "SESSION_REPLAY") && ok;
    accepted_line(&line, linked.p + linked_head + 4, linked_statement, 2);
    ok = exchange(linked.p, linked.n, 200, &line) && ok;
    blob_free(&line);
    ok = verdict_exchange(good.p, good.n, 409, "SESSION_REPLAY") && ok;
    ok = interrupted_end() && ok;
    return dir_is(RECORDS_AB) && ok;
}

/* The discard reads all bytes after the body, so the close of the server is no reset. */
static int bytes_after_the_body(void)
{
    Blob request = {NULL, 0};
    size_t sent;
    int ok;
    if (!serve_start("0", 1))
        return 0;
    need(blob_add(&request, good.p, good.n) && blob_fill(&request, 'x', MORE_BYTES), "a request");
    client_open();
    sent = send_request(request.p, request.n);
    blob_free(&request);
    ok = verdict_ends(200, NULL);
    ok = arrives(sent) && ok;
    return interrupted_end() && ok;
}

/* The second client sends a full request before the first one ends its head. */
static int one_client_at_a_time(void)
{
    static const char part[] = "GET / HTTP/1.1\r\n" HOST;
    const size_t n = sizeof(part) - 1;
    struct pollfd input = {-1, POLLIN, 0};
    int first, early, ok;
    if (!serve_start("0", 1))
        return 0;
    client_open();
    ok = arrives(send_request(get_root, n));
    first = client;
    client_open();
    send_request(good.p, good.n);
    input.fd = client;
    early = poll(&input, 1, SHORT_MS);
    if (early)
        printf("    the second client got a reply or an end before the first one\n");
    client = first;
    send_bytes(get_root + n, sizeof(get_root) - 1 - n);
    ok = reply_ends(404, NULL) && ok;
    client = input.fd;
    replied = 0;
    ok = verdict_ends(200, NULL) && ok;
    return interrupted_end() && ok && !early;
}

/* The faults of one connection do not end the server. EMFILE comes again at each call, so it does. */
static int faults_of_accept(void)
{
    int ok;
    bad_accepts = 1;
    if (!serve_start("0", 1))
        return 0;
    ok = verdict_exchange(good.p, good.n, 200, NULL);
    client_open();
    ok = command_ends(2, 0, "") && ok;
    close(client);
    if (seen->accepts == 5)
        return dir_is(RECORD_A) && ok;
    printf("    the server called accept %u times, want 5\n", seen->accepts);
    return 0;
}

/* Each round has a body that does not come, a fault, a refusal and a check. Only the first one gets no reply. */
static int many_connections(void)
{
    static const char longest[] = COUNT_OF(" 7261596");
    size_t before;
    int i, ok = 1;
    few_files = 1;
    if (!serve_start("0", 1))
        return 0;
    for (i = 0; ok && i < ROUNDS; ++i) {
        before = seen->arrived;
        client_open();
        ok = arrives(before + send_request(longest, sizeof(longest) - 1));
        close(client);
        ok = exchange(s400[0].head, s400[0].n, 400, NULL) && ok;
        ok = empty_refused() && ok;
        ok = verdict_exchange(good.p, good.n, i ? 409 : 200, i ? "SESSION_REPLAY" : NULL) && ok;
    }
    ok = interrupted_end() && ok;
    if (!seen->idle_blocks && seen->writes == 3*ROUNDS)
        return ok;
    printf("    %d blocks were not free at a wait for a connection, want 0; %u writes, want %d\n", seen->idle_blocks,
           seen->writes, 3*ROUNDS);
    return 0;
}

/* The server waits for this, in step 7 or in its first write. */
static int client_goes(int reset)
{
    while (!seen->waiting && elapsed_ms(&began) < CLIENT_MS)
        pause_ms(STEP_MS);
    client_close(reset);
    seen->gone = 1;
    if (seen->waiting)
        return 1;
    printf("    the server did not come to the place where the client leaves\n");
    return 0;
}

/* The first byte of the reply still goes out, and the closed client answers it with a reset. The next write must get
   EPIPE, or the row shows nothing: SIGPIPE comes only with this fault. */
static int closed_in_the_check(void)
{
    int ok;
    leave_in_check = 1;
    if (!serve_start("0", 1))
        return 0;
    client_open();
    send_request(good.p, good.n);
    ok = client_goes(0);
    ok = verdict_exchange(good.p, good.n, 409, "SESSION_REPLAY") && ok;
    ok = interrupted_end() && ok;
    ok = dir_is(RECORD_A) && ok;
    if (seen->write_error == EPIPE)
        return ok;
    printf("    the write after the close gives errno %d, want EPIPE\n", seen->write_error);
    return 0;
}

/* The write must get the fault, or the row shows nothing. */
static int reset_in_the_reply(void)
{
    int ok;
    leave_in_write = 1;
    if (!serve_start("0", 1))
        return 0;
    client_open();
    send_request(good.p, good.n);
    ok = client_goes(1);
    ok = empty_refused() && ok;
    ok = interrupted_end() && ok;
    ok = dir_is(RECORD_A) && ok;
    if (seen->write_error == EPIPE || seen->write_error == ECONNRESET)
        return ok;
    printf("    the write after the reset gives errno %d, want EPIPE or ECONNRESET\n", seen->write_error);
    return 0;
}

#define INPUTS(list) NULL, list, sizeof(list)/sizeof(*list), input_ok
#define SENT(list) NULL, list, sizeof(list)/sizeof(*list), connection_ok
static const Row rows[] = {
    {"O1 input, and the time is over", time_over},
    {"O2 no input, and signals during the wait", time_with_signals},
    {"O3 input, and an interrupt is pending", stop_with_input},
    {"O4 output to a full buffer, then to an empty one", full_then_empty},
    {"O5 a descriptor that is not in a set", not_in_a_set},
    {"O6 room for output after the time limit", late_output},
    {"P1 a bad first line, and more than 8192 bytes with no end", INPUTS(p1)},
    {"P2 HTTP/2.0 and two Host fields", INPUTS(p2)},
    {"P3 HTTP/2.0 and an Origin field", INPUTS(p3)},
    {"P4 an Origin field and a different path", INPUTS(p4)},
    {"P5 a different method and a different path", INPUTS(p5)},
    {"P6 a different method and no Content-Length", INPUTS(p6)},
    {"P7 no Content-Length and a different type", INPUTS(p7)},
    {"P8 a Content-Length over the cap and a different type", INPUTS(p8)},
    {"P9 a different type, and the body does not come", SENT(p9)},
    {"P10 a bad Content-Length and a later fault", INPUTS(p10)},
    {"E1 a head of 8191 bytes", INPUTS(e1)},
    {"E2 a head of 8192 bytes", INPUTS(e2)},
    {"E3 a head of 8193 bytes", INPUTS(e3)},
    {"E4 8192 bytes with no end", INPUTS(e4)},
    {"E5 a Content-Length of 7261596", INPUTS(e5)},
    {"E6 a Content-Length of 7261597", INPUTS(e6)},
    {"E7 a Content-Length that does not fit in 64 or 32 bits", INPUTS(e7)},
    {"E8 a Content-Length with 29 zeros before the 5", INPUTS(e8)},
    {"N1 a field line that ends with LF only", INPUTS(n1)},
    {"N2 a CR in a value", INPUTS(n2)},
    {"N3 a control byte in a value", INPUTS(n3)},
    {"N4 a tab, and bytes of 128 and more, in a value", INPUTS(n4)},
    {"N5 a folded line", INPUTS(n5)},
    {"N6 a blank before the colon", INPUTS(n6)},
    {"N7 a blank before the first field", INPUTS(n7)},
    {"N8 an empty name", INPUTS(n8)},
    {"N9 a name that is not a token", INPUTS(n9)},
    {"N10 a line with no colon", INPUTS(n10)},
    {"N11 a bad request line", INPUTS(n11)},
    {"N12 one CR LF before the request line", INPUTS(n12)},
    {"N13 two CR LF before the request line", INPUTS(n13)},
    {"N14 HTTP/1.0 and HTTP/1.9", INPUTS(n14)},
    {"N15 a different version, or a bad one", INPUTS(n15)},
    {"N16 no Host, or two", INPUTS(n16)},
    {"N17 a different Host", INPUTS(n17)},
    {"N18 localhost, and a Host in a different case", INPUTS(n18)},
    {"N19 an Origin field with any value", INPUTS(n19)},
    {"N20 a path that is almost the same", INPUTS(n20)},
    {"N21 a target with a good authority", INPUTS(n21)},
    {"N22 a target with a different authority, Host, path or scheme", INPUTS(n22)},
    {"N23 a Content-Length that is not one number", INPUTS(n23)},
    {"N24 a Content-Length of 0, and one with leading zeros", INPUTS(n24)},
    {"N25 a Transfer-Encoding", INPUTS(n25)},
    {"N26 the type in a different case, and a different type", INPUTS(n26)},
    {"N27 a different method", INPUTS(n27)},
    {"N28 an Expect field", INPUTS(n28)},
    {"S400 a line with no colon", SENT(s400)},
    {"S403 a different Host", SENT(s403)},
    {"S404 a different path", SENT(s404)},
    {"S405 a different method", SENT(s405)},
    {"S408 4 of the 5 bytes of a body", part_of_a_body},
    {"S411 no Content-Length", SENT(s411)},
    {"S413 a Content-Length over the cap", SENT(s413)},
    {"S415 no Content-Type", SENT(s415)},
    {"S431 more than 8192 bytes with no end", SENT(s431)},
    {"S505 HTTP/2.0", SENT(s505)},
    {"T1 no byte comes", no_byte},
    {"T2 one byte of the head each 50 ms", slow_head},
    {"T3 a good request without its last byte", all_but_one_byte},
    {"T4 a pause before the head and one before the body", two_pauses},
    {"T6 the client is silent after the reply", silent_client},
    {"T7 the client writes with no end", endless_client},
    {"T8 no byte of the reply can go out", blocked_output},
    {"K1 the client closes with no byte", closed_with_no_byte},
    {"K2 the client closes in the head", closed_in_the_head},
    {"K3 the client closes after the head", closed_after_the_head},
    {"S200 the first use of a good proof", first_use},
    {"S409 the second use", second_use},
    {"S422 a wrong proof", wrong_proof},
    {"S500 no record directory", no_directory},
    {"E9 a body of 0, 1, 2 and 3 bytes", no_length_word},
    {"E10 a statement of 33688 and of 33689 bytes", statement_cap},
    {"E11 a statement length over the rest of the body", statement_over_the_rest},
    {"E12 a body of 7261596 bytes", longest_body},
    {"D1 one byte for each write", one_byte_parts},
    {"D2 a CR LF first, and a pause at each border", parts_with_pauses},
    {"D3 two requests in one write", two_requests},
    {"D4 one byte for each write of the server, EINTR and EAGAIN", short_writes},
    {"D5 EINTR and EAGAIN for a read of the server", read_faults},
    {"C1 the body waits for the 100", hundred_then_body},
    {"C2 Expect with a length of 0", expect_with_no_body},
    {"C3 Expect with one byte of the body", expect_with_one_byte},
    {"C4 Expect in HTTP/1.0", expect_in_1_0},
    {"C5 Expect with a fault in the head", SENT(c5)},
    {"T5 a check that is longer than the time of a request", slow_check_ok},
    {"T9 one byte after each kind of reply", byte_after_the_reply},
    {"T10 a complete request ready after the time limit", late_input},
    {"K4 the client closes before the last byte", closed_before_the_last_byte},
    {"K5 the output of the client ends after the body", output_closed_after_the_body},
    {"V1 no memory in a check", no_memory},
    {"G1 the usage errors of serve", usage_errors},
    {"G2 PORT 0 and the URL line", free_port},
    {"G3 a port in use", port_in_use},
    {"G4 the same port again", same_port_again},
    {"G5 the output has no reader", output_with_no_reader},
    {"G6 the address of bind", loopback_only},
    {"G7 no record directory at the start", absent_directory},
    {"G8 no memory one time, then a good request", memory_faults},
    {"G9 no free descriptor below FD_SETSIZE", no_low_descriptor},
    {"J1 SIGINT with no client", interrupt_with_no_client},
    {"J2 SIGINT in the head", interrupt_in_the_head},
    {"J3 SIGINT in the body", interrupt_in_the_body},
    {"J4 SIGINT in the discard", interrupt_in_the_discard},
    {"J5 SIGINT in the check", interrupt_in_the_check},
    {"J6 SIGINT in the first write", interrupt_in_the_reply},
    {"J7 SIGINT after the 100", interrupt_after_the_100},
    {"J8 SIGINT in the head, a second client waits", interrupt_with_a_queue},
    {"J9 SIGTERM with no client, and in the check", terminated},
    {"W1 each fault of a head, then a good head", request_after_each_fault},
    {"W2 a late request, then a good one", request_after_a_late_one},
    {"W3 three clients leave, then a good request", request_after_lost_clients},
    {"W4 a replay, then a session with two links", replay_then_links},
    {"W5 100000 bytes after the body", bytes_after_the_body},
    {"W6 a second client during a head", one_client_at_a_time},
    {"W7 the faults of accept", faults_of_accept},
    {"W8 100 connections with 32 descriptors", many_connections},
    {"K6 the client closes in the check", closed_in_the_check},
    {"K7 the client resets in the first write", reset_in_the_reply}
};

static void run_check(const Row *row)
{
    int status = 0, ok;
    pid_t pid, got;
    fflush(stdout);
    pid = fork();
    need(pid >= 0, "check");
    if (!pid) {
        alarm(LIMIT);
        wait_setup();
        ok = row->run ? row->run() : inputs_ok(row);
        fflush(stdout);
        _exit(!ok);
    }
    do {
        got = waitpid(pid, &status, 0);
    } while (got < 0 && errno == EINTR);
    need(got == pid, "check");
    need((!unlink(record_path) || errno == ENOENT) && (!unlink(linked_path) || errno == ENOENT), "record directory");
    if (WIFEXITED(status) && WEXITSTATUS(status) == NO_RESULT)
        exit(NO_RESULT);
    if (WIFSIGNALED(status))
        printf("    signal %d%s\n", WTERMSIG(status), WTERMSIG(status) == SIGALRM ? ", the time limit" : "");
    ok = WIFEXITED(status) && !WEXITSTATUS(status);
    ++checks;
    failures += !ok;
    printf("%s %s\n", ok ? "PASS" : "FAIL", row->name);
}

/* The good request of the statement in the file NAME: the head, the length word of the statement, the statement and
   the proof file. HEAD and SIZE get the bytes of the head and of the statement. */
static void request_add(int dir, const char *name, Blob *out, size_t *head, size_t *size)
{
    Blob statement = {NULL, 0}, proof = {NULL, 0};
    unsigned char word[4];
    need(file_read(dir, name, &statement) && wrap_proof(&statement, &proof), name);
    zk_word(word, (uint32_t)statement.n);
    head_add(out, ASK, "", sizeof(word) + statement.n + proof.n);
    *head = out->n;
    *size = statement.n;
    need(blob_add(out, word, sizeof(word)) && blob_add(out, statement.p, statement.n)
         && blob_add(out, proof.p, proof.n), "a good request");
    blob_free(&statement);
    blob_free(&proof);
}

/* The name and the path of the record of a statement. */
static void record_at(const unsigned char *statement, char name[65], char path[S12_PATH])
{
    hex_text(statement + RUN_AT, name);
    need(path_join(path, S12_PATH, record_dir, name), "record directory");
}

static void requests_make(void)
{
    const int dir = open("test/s12", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    need(dir >= 0 && file_read(dir, "A.record.bin", &record_a) && file_read(dir, "B.record.bin", &record_b), "the records");
    request_add(dir, "A.bin", &good, &good_head, &good_statement);
    request_add(dir, "B.bin", &linked, &linked_head, &linked_statement);
    need(!close(dir) && blob_add(&wrong, good.p, good.n), "a wrong request");
    wrong.p[wrong.n - 1] ^= 1;
    record_at(good.p + good_head + 4, record_name, record_path);
    record_at(linked.p + linked_head + 4, linked_name, linked_path);
    need(path_join(absent_dir, sizeof(absent_dir), record_dir, "absent"), "record directory");
}

/* The test writes to closed connections, so it ignores SIGPIPE. */
static void servers_setup(const char *build)
{
    const int n = snprintf(record_dir, sizeof(record_dir), "%s/s12-http.XXXXXX", build);
    need(n > 0 && (size_t)n < sizeof(record_dir) && mkdtemp(record_dir), "record directory");
    need(path_join(langc, sizeof(langc), build, "langc"), "langc");
    seen = mmap(NULL, sizeof(*seen), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
    need(seen != MAP_FAILED && signal(SIGPIPE, SIG_IGN) != SIG_ERR, "shared memory");
    requests_make();
}

#undef main
int main(int argc, char **argv)
{
    size_t i;
    if (argc != 2) {
        fprintf(stderr, "usage: s12-http-test BUILD\n");
        return NO_RESULT;
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    servers_setup(argv[1]);
    for (i = 0; i < sizeof(rows)/sizeof(*rows); ++i)
        run_check(rows + i);
    blob_free(&good);
    blob_free(&wrong);
    blob_free(&linked);
    blob_free(&record_a);
    blob_free(&record_b);
    need(!rmdir(record_dir) || failures, "record directory");
    printf("s12 http: %s (%u checks, %u failures)\n", failures ? "FAILED" : "ok", checks, failures);
    return failures != 0;
}
