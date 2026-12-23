#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include "domain.h"
#include "observe.h"
#include <signal.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>

static const char *base, *const dest[] = {
    "obj/a", "obj/b", "obj/c", "obj/d", "obj/e", "obj/f", "obj/g", "obj/h"
};
static int root, image_dir;
static char image_name[256], home[1024];
static Digest image;
static BuildGraph g;
static RunOptions options;
static volatile sig_atomic_t stop;
static LiveRun dry, live, clean, saved;
static unsigned cases, predictions, starts, clean_starts, cuts, max_owned, faults, recoveries;
static size_t max_storage;
static int leases[2] = {-1, -1};
static unsigned released;
static unsigned long long signalled;

static void memory_checks(void)
{
    BuildGraph sample = {0};
    unsigned i;
    size_t n, max = (size_t)-1;
    sample.capacity = sample.worker_cap = 8;
    NEED(!runner_bound(&sample, &n));
    for (i = 1; i <= 8; ++i) {
        sample.workers = i;
        NEED(runner_bound(&sample, &n) && n == 10485760 + 393216 * i);
    }
    sample.workers = 9;
    NEED(!runner_bound(&sample, &n));
    sample.worker_cap = 9;
    sample.workers = 1;
    NEED(!runner_bound(&sample, &n));
    sample.worker_cap = 1;
    sample.count = 9;
    NEED(!runner_bound(&sample, &n));
    NEED(runner_total(max - 6, 2, 3, &n) && n == max);
    NEED(!runner_total(max - 5, 2, 3, &n));
    NEED(runner_total(1, max / 2, 2, &n) && n == max);
    NEED(!runner_total(0, max / 2 + 1, 2, &n));
    NEED(!runner_total(0, 0, 1, &n));
}

static unsigned long long ticks(void)
{
    struct timespec t;
    NEED(!clock_gettime(CLOCK_MONOTONIC, &t));
    return (unsigned long long)t.tv_sec * 1000000000 + t.tv_nsec;
}

static void delay(unsigned ms)
{
    struct timespec t;
    t.tv_sec = ms / 1000;
    t.tv_nsec = (ms % 1000) * 1000000L;
    while (nanosleep(&t, &t))
        NEED(errno == EINTR);
}

static void graceful(int sig)
{
    (void)sig;
    _exit(42);
}

/* Write the output before failing or waiting. Its existence cannot
   allow a consumer to run. Use clock values only in the streams. */
static int child_tool(int argc, char **argv)
{
    char bytes[128];
    unsigned i, n = 0;
    unsigned long long start = ticks();
    const char *mode = argv[1];
    NEED(argc >= 3);
    if (!strcmp(mode, "pairfail") || !strcmp(mode, "pairterm")) {
        pid_t pid = getpid();
        int fd = open(argv[argc - 1], O_RDWR);
        NEED(fd >= 0 && write(fd, &pid, sizeof(pid)) == sizeof(pid));
        NEED(!flock(fd, LOCK_EX) && !close(fd));
        if (!strcmp(mode, "pairterm"))
            raise(SIGTERM);
        return 11;
    }
    if (!strcmp(mode, "grace") || !strcmp(mode, "stubborn") || !strcmp(mode, "held")) {
        int fd = open(argv[argc - 1], O_WRONLY | O_CREAT, 0600);
        pid_t child;
        NEED(fd >= 0 && !flock(fd, LOCK_EX | LOCK_NB));
        NEED(write(fd, "A", 1) == 1);
        NEED(signal(SIGTERM, !strcmp(mode, "grace") ? graceful : SIG_IGN) != SIG_ERR);
        child = fork();
        NEED(child >= 0);
        if (!child) {
            if (strcmp(mode, "held")) {
                close(1);
                close(2);
            }
            delay(5000);
            _exit(98);
        }
        NEED(write(1, "ready", 5) == 5 && write(2, "live", 4) == 4);
        if (!strcmp(mode, "held")) {
            delay(150);
            return 0;
        }
        delay(5000);
        return 97;
    }
    for (i = 2; i + 1 < (unsigned)argc; ++i) {
        int fd = open(argv[i], O_RDONLY);
        ssize_t used;
        NEED(fd >= 0);
        used = read(fd, bytes + n, sizeof(bytes) - n);
        NEED(used >= 0 && n + used < sizeof(bytes));
        n += used;
        NEED(!close(fd));
    }
    if (!n)
        bytes[n++] = 'X';
    put_bytes(AT_FDCWD, argv[argc - 1], bytes, n);
    /* Break A2 on purpose. Keep the output identical but drop
       the manifest entry only in the second private stage. */
    if (!strcmp(mode, "varyset") || !strcmp(mode, "steadyset")) {
        char cwd[1024];
        NEED(getcwd(cwd, sizeof(cwd)));
        put_bytes(AT_FDCWD, "kiln.deps", "src/data\n",
                  !strcmp(mode, "varyset") && strstr(cwd, "/work.8/") ? 0 : 9);
    }
    if (!strcmp(mode, "fail"))
        return 7;
    if (!strcmp(mode, "slowfail")) {
        delay(220);
        return 11;
    }
    if (!strcmp(mode, "streams")) {
        unsigned char block[4096];
        unsigned j;
        memset(block, 'x', sizeof(block));
        for (j = 0; j < 16; ++j) {
            unsigned count = j == 15 ? 4095 : 4096;
            NEED(write(1, block, count) == count);
            NEED(write(2, block, count) == count);
        }
        return 0;
    }
    if (!strcmp(mode, "slow") || !strcmp(mode, "time")) {
        delay(!strcmp(mode, "slow") ? 400 : 65);
        printf("%llu %llu\n", start, ticks());
    }
    return 0;
}

static int new_tree(void)
{
    int dir = test_tree(base);
    NEED(fs_copy(image_dir, image_name, dir, "bin/tools/cc", 0700, &image) == FS_OK);
    put_bytes(dir, "source/src/data", "A", 1);
    return dir;
}

static void graph_start(unsigned n, unsigned k)
{
    root = new_tree();
    strcpy(home, workspace);
    memset(&g, 0, sizeof(g));
    g.count = g.capacity = n;
    g.workers = k;
    g.worker_cap = BUILD_SLOTS;
    options = (RunOptions){0};
    options.stop = &stop;
    stop = 0;
}

static void rule(unsigned i, const char *mode, unsigned needs)
{
    unsigned j;
    BuildRule *r = &g.rule[i];
    action(r, image, mode);
    if (!needs)
        argument(r, ARG_READ, "src/data", 1);
    for (j = 0; j < g.count; ++j)
        if (needs & BIT(j))
            argument(r, ARG_READ, dest[j], 0);
    argument(r, ARG_WRITE, dest[i], 0);
}

static unsigned descriptors(void)
{
    unsigned i, n = 0;
    for (i = 0; i < 256; ++i)
        if (fcntl((int)i, F_GETFD) >= 0)
            ++n;
    return n;
}

static void attempt(const char *dir, LiveRun *r, ActionStatus status)
{
    BuildTree tree;
    BuildIssue issue;
    unsigned i, before = descriptors();
    NEED(build_graph(&g, &issue) == BUILD_OK);
    NEED(tree_open(&tree, dir, TREE_QUERY) == FS_OK);
    predict_files(&tree, &g, &options, &dry);
    tree_close(&tree);
    NEED(!dry.starts && !dry.executed && !dry.count);
    ++predictions;
    NEED(tree_open(&tree, dir, TREE_BUILD) == FS_OK);
    execute_files(&tree, &g, &options, r);
    if (r->status != status)
        fprintf(stderr, "case %u got %d expected %d word %s\n",
                predictions, r->status, status, r->visits);
    NEED(r->status == status);
    for (i = 0; i < 2; ++i) {
        if (leases[i] >= 0) {
            unsigned j;
            for (j = 0; j < 100; ++j) {
                if (!flock(leases[i], LOCK_EX | LOCK_NB))
                    break;
                NEED(errno == EWOULDBLOCK);
                delay(5);
            }
            NEED(j < 100 && !close(leases[i]));
            leases[i] = -1;
            ++released;
        }
    }
    bounds(&g, &dry.prediction, r);
    cuts += audit_events(&g, r);
    {
        size_t n;
        NEED(runner_bound(&g, &n));
        NEED(r->storage >= sizeof(*r) && r->storage + 8388608 <= n);
        if (r->storage > max_storage)
            max_storage = r->storage;
    }
    if (r->child_peak > max_owned)
        max_owned = r->child_peak;
    for (i = 0; i < 2 * BUILD_SLOTS; ++i) {
        char name[32];
        snprintf(name, sizeof(name), "work.%u", i);
        NEED(faccessat(tree.state, name, F_OK, 0) && errno == ENOENT);
    }
    NEED(faccessat(tree.state, "pending", F_OK, 0) && errno == ENOENT);
    NEED(faccessat(tree.state, "committed", F_OK, 0) && errno == ENOENT);
    tree_close(&tree);
    NEED(tree_open(&tree, dir, TREE_BUILD) == FS_OK);
    tree_close(&tree);
    NEED(waitpid(-1, NULL, WNOHANG) < 0 && errno == ECHILD);
    NEED(descriptors() == before);
    if (r == &clean)
        clean_starts += r->starts;
    else {
        ++cases;
        starts += r->starts;
        if (status != RUN_OK)
            ++faults;
    }
}

static void compare_new(void)
{
    int other = new_tree();
    attempt(workspace, &clean, RUN_OK);
    same_outputs(root, other, &g, &live, &clean);
    NEED(!close(other));
}

static void interval(const LiveRun *r, unsigned slot, unsigned long long *a,
                     unsigned long long *b)
{
    const ProcStream *out = &r->step[slot].result.out;
    char text[96] = {0};
    NEED(out->count && out->count < sizeof(text));
    memcpy(text, out->bytes, out->count);
    NEED(sscanf(text, "%llu %llu", a, b) == 2 && *a < *b);
}

static void diamonds(void)
{
    unsigned k;
    int first = -1;
    for (k = 1; k <= 3; ++k) {
        unsigned long long bs, be, cs, ce;
        graph_start(4, k);
        rule(0, "copy", 0);
        rule(1, "time", 1);
        rule(2, "time", 1);
        rule(3, "copy", 6);
        attempt(home, &live, RUN_OK);
        NEED(live.executed == 15 && live.starts == 4 && live.child_peak == (k == 1 ? 1 : 2));
        interval(&live, 1, &bs, &be);
        interval(&live, 2, &cs, &ce);
        NEED(k == 1 ? be <= cs : bs < ce && cs < be);
        printf("s7 diamond k=%u b=%llu..%llu c=%llu..%llu peak=%u visits=%s\n",
               k, bs, be, cs, ce, live.child_peak, live.visits);
        if (k == 1) {
            first = dup(root);
            NEED(first >= 0);
            saved = live;
        } else {
            same_outputs(first, root, &g, &saved, &live);
            NEED(!memcmp(&saved.trace.trace, &live.trace.trace, sizeof(Summary)));
        }
        compare_new();
        attempt(home, &live, RUN_OK);
        NEED(!live.starts && live.hits == 15);
        same_outputs(first, root, &g, &saved, &live);
        NEED(!close(root));
    }
    NEED(!close(first));
}

static void refill(void)
{
    unsigned long long a, b, c, d;
    graph_start(5, 2);
    rule(0, "time", 0);
    rule(1, "slow", 0);
    rule(2, "time", 1);
    rule(3, "copy", 6);
    g.rule[4] = g.rule[2];
    attempt(home, &live, RUN_OK);
    NEED(!strcmp(live.visits, "+0+1-0+2-2-1+3-3"));
    NEED(live.starts == 4 && live.executed == 15 && g.key[4] == 2);
    NEED(live_outputs(&g, &live, 4) == live_outputs(&g, &live, 2));
    interval(&live, 1, &a, &b);
    interval(&live, 2, &c, &d);
    NEED(a < d && c < b);
    printf("s7 refill: ok (slow=%llu..%llu dependent=%llu..%llu visits=%s)\n",
           a, b, c, d, live.visits);
    compare_new();
    NEED(!close(root));
}

static void policies(void)
{
    unsigned keep;
    for (keep = 0; keep <= 1; ++keep) {
        BuildTree tree;
        ActionRecord prior;
        graph_start(5, 2);
        rule(0, "copy", 0);
        rule(1, "slow", 0);
        rule(2, "copy", 0);
        rule(3, "copy", 1);
        rule(4, "copy", 8);
        attempt(home, &live, RUN_OK);
        saved = live;
        compare_new();
        options.keep_going = keep;
        options.force = 1;
        rule(0, "fail", 0);
        attempt(home, &live, RUN_EXIT);
        NEED(dry.prediction.will == 7 && dry.prediction.may == 24);
        NEED(live.failed == 1 && live.executed == (keep ? 7 : 3));
        NEED(live.done == (keep ? 6 : 2) && live.step[0].result.detail == 7);
        NEED(!live_outputs(&g, &live, 3) && !live_outputs(&g, &live, 4));
        NEED(tree_open(&tree, home, TREE_QUERY) == FS_OK);
        NEED(!cache_find(&tree, &live.step[0].row, &prior));
        NEED(cache_last(&tree, &live.step[0].row, &prior));
        NEED(!strcmp(prior.key.hex, saved.step[0].row.key.hex));
        tree_close(&tree);
        exact_file(root, "output/obj/a", "A", 1);
        exact_file(root, "output/obj/d", "A", 1);
        rule(0, "copy", 0);
        options.force = 0;
        attempt(home, &live, RUN_OK);
        NEED(live.hits == 31 && !live.starts);
        compare_new();
        ++recoveries;
        NEED(!close(root));

        graph_start(3, 1);
        options.keep_going = keep;
        rule(0, "fail", 0);
        rule(1, "copy", 0);
        rule(2, "copy", 1);
        attempt(home, &live, RUN_EXIT);
        NEED(dry.prediction.will == 3 && live.executed == (keep ? 3 : 1));
        NEED(live.failed == 1 && live.done == (keep ? 2 : 0));
        NEED(faccessat(root, "output/obj/a", F_OK, 0) && errno == ENOENT);
        rule(0, "copy", 0);
        attempt(home, &live, RUN_OK);
        NEED(live.executed == (keep ? 5 : 7));
        compare_new();
        ++recoveries;
        NEED(!close(root));
    }
    graph_start(3, 2);
    rule(0, "slowfail", 0);
    rule(1, "fail", 0);
    rule(2, "copy", 0);
    attempt(home, &live, RUN_EXIT);
    NEED(live.executed == 3 && live.failed == 3 && live.first_failure == 1);
    NEED(live.step[0].result.detail == 11 && live.step[1].result.detail == 7);
    rule(0, "copy", 0);
    rule(1, "copy", 0);
    attempt(home, &live, RUN_OK);
    compare_new();
    ++recoveries;
    NEED(!close(root));
    puts("s7 policies: ok (2 queued histories, 2 early exits, 2 active failures)");
}

static void pressure(void)
{
    unsigned i;
    graph_start(8, 8);
    options.repeat = 1;
    for (i = 0; i < 8; ++i)
        rule(i, "slow", 0);
    attempt(home, &live, RUN_OK);
    NEED(live.peak == 8 && live.child_peak == 8 && live.starts == 16);
    NEED(live.count == 64 && live.executed == 255);
    compare_new();
    attempt(home, &live, RUN_OK);
    NEED(live.hits == 255 && !live.starts && !live.child_peak);
    NEED(!close(root));
    graph_start(3, 3);
    for (i = 0; i < 3; ++i) {
        rule(i, "streams", 0);
        g.rule[i].cmd.stdout_cap = g.rule[i].cmd.stderr_cap = ACT_BYTES;
    }
    attempt(home, &live, RUN_OK);
    for (i = 0; i < 3; ++i) {
        const ProcResult *p = &live.step[i].result;
        unsigned j;
        NEED(p->out.count == ACT_BYTES && p->err.count == ACT_BYTES);
        for (j = 0; j < ACT_BYTES; ++j)
            NEED(p->out.bytes[j] == 'x' && p->err.bytes[j] == 'x');
    }
    compare_new();
    NEED(!close(root));
    puts("s7 pressure: ok (8 lanes, 16 starts, 64 events, 3 full pairs of streams)");
}

static RunPhase phase;
static unsigned delivered, journal_step;

static void cancel(int sig)
{
    (void)sig;
    stop = 1;
}

static void lease(RunPhase point, unsigned key)
{
    char name[128];
    if (point != PH_STREAM || key > 1 || leases[key] >= 0)
        return;
    snprintf(name, sizeof(name), "output/.kiln/work.%u/out/output/%s", key, dest[key]);
    leases[key] = openat(root, name, O_RDONLY | O_CLOEXEC);
    NEED(leases[key] >= 0);
    NEED(flock(leases[key], LOCK_EX | LOCK_NB) && errno == EWOULDBLOCK);
}

static void inject(RunPhase point, unsigned key)
{
    if (!delivered && point == phase && !journal_step && !key) {
        lease(point, key);
        signalled = ticks();
        ++delivered;
        NEED(!raise(SIGINT));
    }
}

static void journal(unsigned step)
{
    if (!delivered && step == journal_step) {
        ++delivered;
        NEED(!raise(SIGINT));
    }
}

static void interrupt_case(RunPhase at, unsigned step, const char *mode,
                           unsigned issued, unsigned committed)
{
    unsigned long long begin, elapsed;
    graph_start(2, 1);
    rule(0, mode, 0);
    rule(1, "copy", 0);
    phase = at;
    delivered = 0;
    journal_step = step;
    options.phase = inject;
    options.journal = journal;
    options.repeat = at == PH_REPEAT;
    begin = ticks();
    attempt(home, &live, RUN_INTERRUPT);
    elapsed = ticks() - begin;
    NEED(delivered == 1 && stop && live.done == committed && live.starts == issued);
    NEED(dry.prediction.will == 3 && live.executed == (issued ? 1 : 0));
    if (committed)
        exact_file(root, "output/obj/a", "A", 1);
    else
        NEED(faccessat(root, "output/obj/a", F_OK, 0) && errno == ENOENT);
    if (phase == PH_STREAM) {
        const ProcResult *r = &live.step[0].result;
        NEED(r->out.count == 5 && r->err.count == 4);
        if (!strcmp(mode, "stubborn")) {
            NEED(r->tag == PROC_SIGNAL && r->detail == SIGKILL);
            NEED(ticks() - signalled >= 90000000 && elapsed < 2500000000ULL);
        } else {
            NEED(r->tag == PROC_EXIT && r->detail == 42);
        }
    }
    printf("s7 interrupt phase=%u journal=%u tool=%s starts=%u done=%u ns=%llu\n",
           (unsigned)phase, step, mode, issued, live.done, elapsed);
    stop = 0;
    options.phase = NULL;
    options.journal = NULL;
    options.repeat = 0;
    rule(0, "copy", 0);
    attempt(home, &live, RUN_OK);
    NEED(live.executed == (3 ^ committed));
    compare_new();
    ++recoveries;
    NEED(!close(root));
}

static void interrupts(void)
{
    struct sigaction handler = {0};
    handler.sa_handler = cancel;
    sigemptyset(&handler.sa_mask);
    NEED(!sigaction(SIGINT, &handler, NULL));
    interrupt_case(PH_SNAPSHOT, 0, "copy", 0, 0);
    interrupt_case(PH_LAUNCH, 0, "copy", 0, 0);
    interrupt_case(PH_WAIT, 0, "slow", 1, 0);
    interrupt_case(PH_STREAM, 0, "grace", 1, 0);
    interrupt_case(PH_STREAM, 0, "stubborn", 1, 0);
    interrupt_case(PH_EXIT, 0, "copy", 1, 0);
    interrupt_case(PH_VALIDATE, 0, "copy", 1, 0);
    interrupt_case(PH_REPEAT, 0, "copy", 1, 0);
    interrupt_case(PH_UPLOAD, 0, "copy", 1, 0);
    interrupt_case(PH_UPLOAD, 1, "copy", 1, 0);
    interrupt_case(PH_UPLOAD, 2, "copy", 1, 1);
    interrupt_case(PH_BETWEEN, 0, "copy", 1, 1);
}

static unsigned active;

static void all_started(RunPhase point, unsigned key)
{
    if (point == PH_WAIT)
        active |= BIT(key);
    if (!delivered && active == g.keys) {
        ++delivered;
        NEED(!raise(SIGINT));
    }
}

static void both_streams(RunPhase point, unsigned key)
{
    lease(point, key);
    if (!delivered && leases[0] >= 0 && leases[1] >= 0) {
        ++delivered;
        signalled = ticks();
        NEED(!raise(SIGINT));
    }
}

static void public_cuts(void)
{
    unsigned k;
    for (k = 1; k <= 2; ++k) {
        unsigned issued = k == 1 ? 1 : 3;
        graph_start(2, k);
        rule(0, "slow", 0);
        rule(1, "slow", 0);
        delivered = active = journal_step = 0;
        phase = PH_WAIT;
        options.phase = k == 1 ? inject : all_started;
        attempt(home, &live, RUN_INTERRUPT);
        NEED(delivered == 1 && live.failed == issued && !live.done);
        NEED(dry.prediction.will == 3 && live.executed == issued && live.starts == k);
        NEED(live.child_peak == k && !live.hits);
        NEED(faccessat(root, "output/obj/a", F_OK, 0) && errno == ENOENT);
        NEED(faccessat(root, "output/obj/b", F_OK, 0) && errno == ENOENT);
        stop = 0;
        options.phase = NULL;
        attempt(home, &live, RUN_OK);
        NEED(live.executed == 3 && dry.prediction.will == 3);
        compare_new();
        ++recoveries;
        NEED(!close(root));
    }
    puts("s7 public cuts: ok (will=3, executed=1/3, same-key recovery=3/3)");
}

static void groups(void)
{
    unsigned long long elapsed;
    graph_start(3, 2);
    rule(0, "grace", 0);
    rule(1, "stubborn", 0);
    rule(2, "copy", 0);
    delivered = 0;
    options.keep_going = 1;
    options.phase = both_streams;
    attempt(home, &live, RUN_INTERRUPT);
    elapsed = ticks() - signalled;
    NEED(elapsed >= 90000000 && elapsed < 2500000000ULL);
    NEED(delivered == 1 && live.failed == 3 && !live.done && live.executed == 3);
    NEED(dry.prediction.will == 7 && live.step[2].status == RUN_BLOCKED);
    NEED(live.step[0].result.tag == PROC_EXIT && live.step[0].result.detail == 42);
    NEED(live.step[1].result.tag == PROC_SIGNAL && live.step[1].result.detail == SIGKILL);
    options.phase = NULL;
    stop = 0;
    rule(0, "copy", 0);
    rule(1, "copy", 0);
    attempt(home, &live, RUN_OK);
    NEED(live.executed == 7);
    compare_new();
    ++recoveries;
    NEED(!close(root));

    graph_start(2, 2);
    rule(0, "held", 0);
    rule(1, "copy", 0);
    g.rule[0].cmd.seconds = 1;
    options.phase = lease;
    attempt(home, &live, RUN_OK);
    NEED(live.done == 3 && live.starts == 2);
    NEED(live.step[0].result.tag == PROC_EXIT && !live.step[0].result.detail);
    options.phase = NULL;
    compare_new();
    NEED(!close(root));

    graph_start(2, 2);
    rule(0, "stubborn", 0);
    g.rule[0].cmd.seconds = 1;
    rule(1, "time", 0);
    options.phase = lease;
    attempt(home, &live, RUN_TIMEOUT);
    NEED(live.done == 2 && live.failed == 1 && live.executed == 3);
    NEED(live.step[0].result.tag == PROC_TIMEOUT);
    NEED(live.step[0].result.out.count == 5 && live.step[0].result.err.count == 4);
    NEED(faccessat(root, "output/obj/a", F_OK, 0) && errno == ENOENT);
    options.phase = NULL;
    rule(0, "copy", 0);
    attempt(home, &live, RUN_OK);
    NEED(live.executed == 1 && live.hits == 2);
    compare_new();
    ++recoveries;
    NEED(!close(root));
    NEED(released == 6);
    printf("s7 groups: ok (%u released leases, two group cancel and cleanup %llu ns, "
           "inherited pipes, independent timeout)\n", released, elapsed);
}

/* The second process exits while the first is in validation.
   Draining it during file work must not admit a third decision. */
static void slow_check(RunPhase point, unsigned key)
{
    if (point == PH_VALIDATE && key == 0)
        delay(450);
}

static int barriers[2] = {-1, -1};

static void wait_for_pair(RunPhase point, unsigned key)
{
    unsigned i;
    if (point == PH_LAUNCH && key < 2) {
        char name[128];
        snprintf(name, sizeof(name), "output/.kiln/work.%u/out/output/%s", key, dest[key]);
        barriers[key] = openat(root, name, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        NEED(barriers[key] >= 0 && !flock(barriers[key], LOCK_EX | LOCK_NB));
    }
    if (point != PH_WAIT || delivered)
        return;
    active |= BIT(key);
    if (active != 3)
        return;
    ++delivered;
    /* Release both leaders, then wait for each exit without reaping
       it. The next poll has both results regardless of host timing. */
    for (i = 0; i < 2; ++i) {
        unsigned j;
        pid_t pid = 0;
        siginfo_t info = {0};
        for (j = 0; j < 2000; ++j) {
            if (pread(barriers[i], &pid, sizeof(pid), 0) == sizeof(pid))
                break;
            delay(1);
        }
        NEED(j < 2000 && pid > 0 && !close(barriers[i]));
        barriers[i] = -1;
        for (j = 0; j < 2000; ++j) {
            NEED(!waitid(P_PID, pid, &info, WEXITED | WNOHANG | WNOWAIT));
            if (info.si_pid)
                break;
            delay(1);
        }
        NEED(j < 2000 && info.si_pid == pid);
    }
}

static void observed_failures(void)
{
    graph_start(3, 2);
    rule(0, "time", 0);
    rule(1, "slowfail", 0);
    rule(2, "copy", 0);
    options.phase = slow_check;
    attempt(home, &live, RUN_EXIT);
    NEED(live.executed == 3 && live.done == 1 && live.failed == 2);
    NEED(!strcmp(live.visits, "+0+1-0") && live.first_failure == 1);
    NEED(faccessat(root, "output/obj/c", F_OK, 0) && errno == ENOENT);
    options.phase = NULL;
    rule(1, "copy", 0);
    attempt(home, &live, RUN_OK);
    NEED(live.hits == 1 && live.executed == 6);
    compare_new();
    ++recoveries;
    NEED(!close(root));

    graph_start(3, 2);
    rule(0, "pairfail", 0);
    rule(1, "pairterm", 0);
    rule(2, "copy", 0);
    delivered = active = 0;
    options.phase = wait_for_pair;
    attempt(home, &live, RUN_EXIT);
    NEED(delivered && live.first_failure == 0 && live.failed == 3);
    NEED(live.step[0].status == RUN_EXIT && live.step[0].result.detail == 11);
    NEED(live.step[1].status == RUN_SIGNAL && live.step[1].result.detail == SIGTERM);
    NEED(live.executed == 3 && live.starts == 2 && !live.done);
    options.phase = NULL;
    rule(0, "copy", 0);
    rule(1, "copy", 0);
    attempt(home, &live, RUN_OK);
    compare_new();
    ++recoveries;
    NEED(!close(root));

    graph_start(3, 2);
    rule(0, "fail", 0);
    rule(1, "time", 0);
    rule(2, "copy", 0);
    options.repeat = 1;
    attempt(home, &live, RUN_EXIT);
    NEED(live.executed == 3 && live.done == 2 && live.failed == 1);
    NEED(live.starts == 3 && live.step[1].starts == 2);
    NEED(live.step[2].status == RUN_BLOCKED);
    options.repeat = 0;
    rule(0, "copy", 0);
    attempt(home, &live, RUN_OK);
    NEED(live.hits == 2 && live.executed == 5);
    compare_new();
    ++recoveries;
    NEED(!close(root));
    puts("s7 failure order: ok (exit during validation, same turn, active repeat)");
}

/* A deliberate SIGKILL has no return status from execute_files.
   Kill only the test coordinator. Its only child has already exited.
   Persist the observed prefix separately from the action store. */
static void cut_writer(unsigned step)
{
    if (step == journal_step) {
        unsigned i;
        const EventKind expected[] = {EV_BEGIN, EV_OWN, EV_START, EV_EXIT};
        const unsigned owned[] = {0, 1, 1, 0};
        NEED(live.count == 4 && live.executed == 1 && live.starts == 1 && !live.done);
        NEED(live.prediction.will == 1 && !live.prediction.hit);
        NEED(!strcmp(live.visits, "+0") && !live_outputs(&g, &live, 0));
        for (i = 0; i < 4; ++i) {
            const RunEvent *e = &live.events[i];
            NEED(e->kind == expected[i] && e->key == 0 && !e->lane && e->busy == 1);
            NEED(e->attempt == !!i && e->children == owned[i]);
        }
        NEED(waitpid(-1, NULL, WNOHANG) < 0 && errno == ECHILD);
        put_bytes(root, "prefix", live.events, 4 * sizeof(RunEvent));
        raise(SIGKILL);
    }
}

static void journal_cuts(void)
{
    unsigned j;
    for (j = 1; j <= 2; ++j) {
        BuildTree tree;
        Digest before, after;
        const char *record = j == 1 ? "pending" : "committed";
        int other, status;
        unsigned spare = descriptors();
        pid_t writer;
        graph_start(1, 1);
        rule(0, "copy", 0);
        attempt(home, &live, RUN_OK);
        compare_new();
        saved = live;
        put_bytes(root, "source/src/data", "B", 1);
        NEED(tree_open(&tree, home, TREE_QUERY) == FS_OK);
        predict_files(&tree, &g, &options, &dry);
        NEED(!dry.count && !dry.starts && dry.prediction.will == 1);
        NEED(dry.step[0].reason.kind == WHY_SOURCE);
        tree_close(&tree);
        journal_step = j;
        writer = fork();
        NEED(writer >= 0);
        if (!writer) {
            options.journal = cut_writer;
            NEED(tree_open(&tree, home, TREE_BUILD) == FS_OK);
            execute_files(&tree, &g, &options, &live);
            _exit(99);
        }
        NEED(waitpid(writer, &status, 0) == writer);
        NEED(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
        NEED(!faccessat(root, "prefix", F_OK, 0));
        NEED(tree_open(&tree, home, TREE_QUERY) == FS_OK);
        NEED(fs_digest(tree.state, record, &before) == FS_OK);
        predict_files(&tree, &g, &options, &dry);
        NEED(!dry.count && !dry.starts && dry.prediction.will == (j == 1));
        NEED(dry.prediction.hit == (j == 2));
        NEED(fs_digest(tree.state, record, &after) == FS_OK && !strcmp(before.hex, after.hex));
        tree_close(&tree);
        exact_file(root, "output/obj/a", "B", 1);
        attempt(home, &live, RUN_OK);
        NEED(live.starts == (j == 1) && live.hits == (j == 2));
        other = new_tree();
        put_bytes(other, "source/src/data", "B", 1);
        attempt(workspace, &clean, RUN_OK);
        same_outputs(root, other, &g, &live, &clean);
        NEED(!close(other));
        attempt(home, &live, RUN_OK);
        NEED(!live.starts && live.hits == 1);
        put_bytes(root, "source/src/data", "A", 1);
        attempt(home, &live, RUN_OK);
        NEED(!live.starts && live.hits == 1);
        NEED(!strcmp(saved.step[0].row.key.hex, live.step[0].row.key.hex));
        compare_new();
        NEED(!close(root) && descriptors() == spare);
    }
    puts("s7 coordinator kill: ok (2 injected SIGKILL cuts, 2 starts, 4 query checks, "
         "10 prefix boundaries, pending rerun, committed hit, retained older key)");
}

static void discovery_samples(void)
{
    unsigned i;
    graph_start(3, 2);
    rule(0, "varyset", 0);
    g.rule[0].cmd.args[1].kind = ARG_DISCOVER;
    rule(1, "time", 0);
    rule(2, "copy", 1);
    options.repeat = 1;
    for (i = 0; i < 2; ++i) {
        BuildTree tree;
        ActionRecord missing;
        attempt(home, &live, RUN_DIFFER);
        NEED(live.executed == (i ? 1 : 3) && live.starts == (i ? 2 : 4));
        NEED(live.failed == 1 && live.done == 2 && live.step[0].starts == 2);
        NEED(live.step[0].row.found == 1 && live.step[2].status == RUN_BLOCKED);
        NEED(tree_open(&tree, home, TREE_QUERY) == FS_OK);
        NEED(!cache_find(&tree, &live.step[0].row, &missing));
        NEED(!cache_last(&tree, &live.step[0].row, &missing));
        tree_close(&tree);
        NEED(faccessat(root, "output/obj/a", F_OK, 0) && errno == ENOENT);
        NEED(faccessat(root, "output/obj/c", F_OK, 0) && errno == ENOENT);
    }
    rule(0, "steadyset", 0);
    g.rule[0].cmd.args[1].kind = ARG_DISCOVER;
    attempt(home, &live, RUN_OK);
    NEED(live.executed == 5 && live.starts == 4 && live.hits == 2);
    NEED(live.step[0].row.found == 1);
    compare_new();
    ++recoveries;
    attempt(home, &live, RUN_OK);
    NEED(live.hits == 7 && !live.starts);
    NEED(!close(root));
    puts("s7 repeat discovery: ok (equal bytes, 2 refusals on changed sets, recovery, 3 hits)");
}

int main(int argc, char **argv)
{
    char path[4096], *leaf;
    if (!strcmp(argv[0], "/tools/cc"))
        return child_tool(argc, argv);
    NEED(argc == 2 && realpath(argv[0], path));
    base = argv[1];
    leaf = strrchr(path, '/');
    NEED(leaf && strlen(leaf + 1) < sizeof(image_name));
    strcpy(image_name, leaf + 1);
    *leaf = 0;
    image_dir = open(path, O_RDONLY | O_DIRECTORY);
    NEED(image_dir >= 0 && fs_digest(image_dir, image_name, &image) == FS_OK);
    memory_checks();
    diamonds();
    refill();
    policies();
    pressure();
    interrupts();
    NEED(max_owned == 8 && recoveries == 17 && faults == 17);
    public_cuts();
    groups();
    NEED(recoveries == 21 && faults == 21);
    observed_failures();
    NEED(recoveries == 24 && faults == 24);
    journal_cuts();
    discovery_samples();
    NEED(faults == 26 && recoveries == 25);
    {
        struct rusage usage;
        unsigned long rss;
        NEED(!getrusage(RUSAGE_SELF, &usage));
        rss = usage.ru_maxrss;
#ifndef __APPLE__
        rss *= 1024;
#endif
        NEED(max_storage + 8388608 <= 13631488);
        printf("s7 memory: ok (owned %lu plus stack 8388608, bound 13631488, "
               "test process peak RSS %lu bytes)\n", (unsigned long)max_storage, rss);
    }
    printf("s7 workers: ok (%u attempts, %u faults, %u recoveries, %u predictions, "
           "%u starts, %u clean starts, %u boundaries, peak %u)\n",
           cases, faults, recoveries, predictions, starts, clean_starts, cuts, max_owned);
    NEED(!close(image_dir));
    return 0;
}
