/* A compiled runner for each accepted graph with n = 0..3 and k = 1..3.
   Usage: native-runners LANGC TCC WORK [plan|field]. LANGC, TCC and WORK
   are absolute paths. The test makes one new folder in WORK and removes it
   when all checks pass.

   test/graphs.c supplies the enumeration, the model input and the model
   comparison. For each matrix, `relation` first does its usual runs in this
   process. Then this file writes the same graph as a Kiln FILE, makes a
   runner with `langc build` and starts it three times: a cold run, a second
   run in the same tree, and a clean run in a new tree. A runner has no
   option for a clean run, so the new tree is the clean form.

   The model replays the visits of each reply. The reply must have the bytes
   that the model gives, up to the field child_peak. The rest of the reply
   goes to audit_events. A reply has no command digest, tool digest or read
   digest. Thus the test reads those from the store that the runner wrote.

   The compiler is this program with the name G_CC. It counts one start and
   then becomes TCC.

   Controls that must fail, at n=2 k=1 a->b: `plan` makes the runner from the
   graph with no edge, `field` changes one digit of one output digest that
   the model expects. */
#define S7_WORKERS
#define main sweep_main
#include "../graphs.c"
#undef main
#include "../exec.h"

#include <ftw.h>
#include <signal.h>
#include <time.h>

#define G_CC "counted-tcc"
#define G_REAL "KILN_TEST_REAL_CC"
#define G_LOG "KILN_TEST_CC_LOG"
#define G_INSIDE "runs in this process"
#define G_ADD(...) do { \
    int more = snprintf(g_want + g_used, sizeof(g_want) - g_used, __VA_ARGS__); \
    NEED(more >= 0 && (size_t)more < sizeof(g_want) - g_used); \
    g_used += more; \
} while (0)

/* The wait limit of one command in ms. It is not the limit of an action. */
enum { G_TEXT = 65536, G_PATH = 1200, G_LIMIT = 120000, G_MADE = 90 };

typedef struct { int code; unsigned long ms; size_t n[2]; char data[2][G_TEXT]; } GReply;

static const char g_head[] =
    "def out : Root := outputRoot \"obj\"\n"
    "def hash : Digest := digest \"%s\"\n"
    "tool cc : Tool := program \"/tools/cc\" hash true\n"
    "def opts : Settings := settings (loc out \"work\") (limits 60 256 256) nil\n";
static const char g_reply[] =
    "{\"schema\":\"kiln-native-v1\",\"target\":\"all\",\"form\":\"runner\"}\n";

static char *g_langc;
static const char *g_control = "", *g_phase = "setup";
static char g_home[G_PATH], g_plan[G_PATH], g_tcc[G_PATH], g_log[G_PATH], g_runner[G_PATH];
static GReply g_got;
static char g_want[G_TEXT];
static size_t g_used;
static Digest g_digest[G_MADE];
static unsigned g_n, g_k, g_mask, g_made, g_runs, g_model, g_tools, g_top[4];
static unsigned long g_since, g_slowest;

static unsigned long g_now(void)
{
    struct timespec now;
    NEED(!clock_gettime(CLOCK_MONOTONIC, &now));
    return (unsigned long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static void g_enter(const char *phase)
{
    g_phase = phase;
    g_since = g_now();
}

static unsigned g_parents(unsigned i)
{
    return (g_mask >> (i * g_n)) & (BIT(g_n) - 1);
}

static int g_faulty(const char *control)
{
    return !strcmp(g_control, control) && g_n == 2 && g_mask == 4;
}

/* Each failure stops the test through exit, also one in a shared helper.
   This function then prints the graph, the time and the tags. */
static void g_live(const char *name, const LiveRun *r)
{
    unsigned i;
    fprintf(stderr, "  %s: status %u%s, starts %u, executed %u, hit %u, visits %s\n",
            name, (unsigned)r->status, r->status == RUN_TIMEOUT ? " (Timeout)" : "",
            r->starts, r->executed, r->hits, r->visits);
    for (i = 0; i < g_n && r->status != RUN_OK; ++i)
        fprintf(stderr, "    slot %u: status %u, starts %u, process tag %u%s\n", i,
                (unsigned)r->step[i].status, r->step[i].starts,
                (unsigned)r->step[i].result.tag,
                r->step[i].status == RUN_TIMEOUT ? " (Timeout)" : "");
}

static void g_context(void)
{
    unsigned i, j, edges = 0;
    if (!*g_phase)
        return;
    fprintf(stderr, "stopped at n=%u k=%u matrix=%u edges=", g_n, g_k, g_mask);
    for (i = 0; i < g_n; ++i)
        for (j = 0; j < g_n; ++j)
            if (g_parents(i) & BIT(j))
                fprintf(stderr, "%s%s->%s", edges++ ? "," : "", names[j] + 4, names[i] + 4);
    fprintf(stderr, "%s phase=%s, %lu ms in this phase\n", edges ? "" : "none", g_phase,
            g_now() - g_since);
    if (!strcmp(g_phase, G_INSIDE)) {
        g_live("cold", &cold);
        g_live("second", &hit);
        g_live("clean", &clean);
    } else {
        fprintf(stderr, "last command: exit %d after %lu ms\n  out: %s\n  err: %s\n",
                g_got.code, g_got.ms, g_got.data[0], g_got.data[1]);
    }
}

static void g_fault(const char *what)
{
    fprintf(stderr, "FAIL %s\n", what);
    exit(1);
}

static int g_compiler(char **argv)
{
    const char *log = getenv(G_LOG);
    int fd = log ? open(log, O_WRONLY | O_APPEND | O_CREAT, 0600) : -1;
    if (fd < 0 || write(fd, "x", 1) != 1 || close(fd))
        return 126;
    argv[0] = getenv(G_REAL);
    if (argv[0])
        execv(argv[0], argv);
    return 127;
}

/* The replies go to files, so no pipe can block. */
static void g_start(char **argv)
{
    static const char *const stream[] = {"stdout", "stderr"};
    const struct timespec nap = {0, 2000000};
    const unsigned long from = g_now();
    int status = 0, i, fd;
    pid_t pid = fork(), got = 0;
    NEED(pid >= 0);
    if (!pid) {
        fd = open("/dev/null", O_RDONLY);
        if (fd < 0 || dup2(fd, 0) < 0 || close(fd))
            _exit(126);
        for (i = 0; i < 2; ++i) {
            fd = openat(progress, stream[i], O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (fd < 0 || dup2(fd, i + 1) < 0 || close(fd))
                _exit(126);
        }
        execv(argv[0], argv);
        _exit(127);
    }
    while (!got && g_now() - from < G_LIMIT) {
        got = waitpid(pid, &status, WNOHANG);
        if (!got)
            nanosleep(&nap, NULL);
    }
    NEED(!got || got == pid);
    if (!got)
        NEED(!kill(pid, SIGKILL) && waitpid(pid, &status, 0) == pid);
    g_got.ms = g_now() - from;
    g_got.code = WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status);
    for (i = 0; i < 2; ++i)
        g_got.n[i] = whole(progress, stream[i], g_got.data[i], G_TEXT);
}

static void g_write_plan(void)
{
    FILE *f = fopen(g_plan, "wb");
    unsigned i, j;
    NEED(f);
    fprintf(f, g_head, cc.hex);
    for (i = 0; i < g_n; ++i)
        fprintf(f, "def file%u : Loc out := loc out \"%s\"\n", i, names[i] + 4);
    for (i = 0; i < g_n; ++i) {
        const unsigned reads = g_faulty("plan") ? 0 : g_parents(i);
        fprintf(f, "rule %s : Rule := action (command cc opts (cons (literal \"%s\") ",
                modes[i], modes[i]);
        for (j = 0; j < g_n; ++j)
            if (reads & BIT(j))
                fprintf(f, "(cons (readArg file%u) ", j);
        fprintf(f, "(cons (writeArg file%u) nil)", i);
        for (j = 0; j <= population(reads); ++j)
            fputc(')', f);
        fprintf(f, ") (cons (output file%u) nil)\n", i);
    }
    fprintf(f, "target all : Graph %u %u := graph %u ", g_n, g_k, g_k);
    for (i = 0; i < g_n; ++i)
        fprintf(f, "(cons %s ", modes[i]);
    fputs("nil", f);
    for (i = 0; i < g_n; ++i)
        fputc(')', f);
    fputc('\n', f);
    NEED(!ferror(f) && !fclose(f));
}

static void g_build(void)
{
    char *argv[] = {g_langc, "build", g_plan, "all", "-o", g_runner, "--tcc", g_tcc, NULL};
    char name[64];
    struct stat st;
    g_enter("make the runner");
    g_write_plan();
    snprintf(name, sizeof(name), "runner-%u-%u-%u", g_n, g_k, g_mask);
    combine(g_runner, sizeof(g_runner), g_home, name);
    NEED(access(g_runner, F_OK) && errno == ENOENT && g_made < G_MADE);
    g_start(argv);
    if (g_got.code || g_got.n[1] || strcmp(g_got.data[0], g_reply))
        g_fault("langc build must make a runner");
    NEED(!access(g_runner, X_OK));
    NEED(fs_digest(progress, name, &g_digest[g_made++]) == FS_OK);
    NEED(!stat(g_log, &st) && st.st_size == (off_t)g_made);
}

static void g_set(unsigned mask)
{
    unsigned i, n = 0;
    G_ADD("[");
    for (i = 0; i < BUILD_SLOTS; ++i)
        if (mask & BIT(i))
            G_ADD("%s%u", n++ ? "," : "", i);
    G_ADD("]");
}

/* The reply that the model gives, up to the field peak. */
static void g_expect(const ModelResult *m, unsigned top)
{
    unsigned i;
    NEED(!m->failed && !m->blocked);
    g_used = 0;
    G_ADD("{\"schema\":\"kiln-build-v1\",\"target\":\"all\",\"slots\":[");
    for (i = 0; i < g_n; ++i)
        G_ADD("%s[\"%s\",%u]", i ? "," : "", modes[i], i);
    G_ADD("],\"status\":\"Ok\",\"starts\":%u,\"executed\":", population(m->executed));
    g_set(m->executed);
    G_ADD(",\"hit\":");
    g_set(m->hits);
    G_ADD(",\"steps\":[");
    for (i = 0; i < g_n; ++i) {
        const ModelEntry *e = model_outputs(&graph, &m->store, i);
        const unsigned ran = (m->executed >> i) & 1;
        NEED(e && e->count == 1 && m->reason[i].kind == (ran ? NO_ENTRY : HIT));
        G_ADD("%s{\"slot\":%u,\"status\":\"Ok\",\"starts\":%u,\"decision\":", i ? "," : "", i, ran);
        if (ran)
            G_ADD("{\"Miss\":{\"reason\":\"NoEntry\"}}");
        else
            G_ADD("{\"Hit\":\"%s\"}", e->key.hex);
        G_ADD(",\"key\":\"%s\",\"outputs\":[[\"output/%s\",\"%s\"]],\"process\":%s}",
              e->key.hex, e->outputs[0].loc.path, e->outputs[0].digest.hex,
              ran ? "{\"Exit\":[0,\"\",\"\"]}" : "null");
    }
    G_ADD("],\"peak\":%u,", top);
}

/* The fields after `steps`: peak, child_peak, visits and events. One comma
   is between two events, and the reply ends after its newline. The length
   check finds bytes after a NUL, which strcmp does not see. */
static void g_events(LiveRun *live)
{
    static const char *const kind[] = {"begin", "own", "start", "exit", "ok", "fail", "block"};
    static const char next[] = "\",\"events\":[", end[] = "]}\n";
    const char *p = strstr(g_got.data[0], ",\"peak\":");
    char text[8];
    int used = 0, more;
    size_t n;
    memset(live, 0, sizeof(*live));
    if (!p || sscanf(p, ",\"peak\":%u,\"child_peak\":%u,\"visits\":\"%n",
                     &live->peak, &live->child_peak, &used) != 2 || !used)
        g_fault("the reply must have events");
    p += used;
    n = strspn(p, "+-0123456789");
    if (n >= sizeof(live->visits) || strncmp(p + n, next, strlen(next)))
        g_fault("the reply must have visits");
    memcpy(live->visits, p, n);
    p += n + strlen(next);
    more = *p == '[';
    while (more) {
        RunEvent *e = &live->events[live->count];
        unsigned i = 0;
        used = 0;
        if (live->count == RUN_EVENTS ||
            sscanf(p, "[\"%7[a-z]\",%u,%u,%u,%u,%u]%n", text, &e->key, &e->lane,
                   &e->attempt, &e->busy, &e->children, &used) != 6 || !used)
            g_fault("an event must have six fields");
        while (i < sizeof(kind) / sizeof(*kind) && strcmp(text, kind[i]))
            ++i;
        if (i == sizeof(kind) / sizeof(*kind))
            g_fault("an event must have a known kind");
        e->kind = i;
        g_tools += i == EV_START;
        ++live->count;
        p += used;
        more = *p == ',' && p[1] == '[';
        p += more;
    }
    if (strcmp(p, end) || (size_t)(p - g_got.data[0]) + strlen(end) != g_got.n[0])
        g_fault("the reply must end after the events");
}

/* The bytes of the reply are equal to those of the model, so its sets are
   the sets of the reply. The rows come from the store of the runner. */
static void g_fill(LiveRun *live)
{
    BuildTree tree;
    RunOptions opts = {0};
    unsigned i;
    opts.stop = &stop;
    NEED(tree_open(&tree, workspace, TREE_QUERY) == FS_OK);
    predict_files(&tree, &graph, &opts, &dry);
    tree_close(&tree);
    NEED(dry.prediction.hit == graph.keys);
    live->status = RUN_OK;
    live->executed = observed.executed;
    live->starts = population(observed.executed);
    live->hits = observed.hits;
    live->done = graph.keys;
    live->first_failure = BUILD_SLOTS;
    for (i = 0; i < g_n; ++i) {
        const int ran = (observed.executed & BIT(i)) != 0;
        live->step[i].row = dry.step[i].row;
        live->step[i].status = RUN_OK;
        live->step[i].starts = ran;
        live->step[i].reason.kind = ran ? WHY_NONE_FOUND : WHY_HIT;
        live->state[i] = COMPLETED;
    }
}

static void g_check(LiveRun *live)
{
    BuildIssue issue;
    size_t same = 0;
    if (g_got.code || g_got.n[1])
        g_fault("the runner must exit with 0 and an empty stderr");
    g_events(live);
    NEED(model_run(&graph, &input, word, &expected_run));
    if (!model_run(&graph, &input, live->visits, &observed))
        g_fault("the visits must be an order of this graph");
    NEED(build_schedule(&graph, live->visits, &live->trace, &issue) == BUILD_OK);
    if (g_faulty("field"))
        observed.store.entry[1].outputs[0].digest.hex[0] ^= 1;
    g_expect(&observed, live->trace.peak);
    while (same < g_used && g_want[same] == g_got.data[0][same])
        ++same;
    if (same < g_used) {
        fprintf(stderr, "first difference at byte %lu: want %.24s got %.24s\n  want: %s\n",
                (unsigned long)same, g_want + same, g_got.data[0] + same, g_want);
        g_fault("the reply must be the reply of the model");
    }
    NEED(observed.executed == (live == &hit ? 0 : graph.keys));
    NEED(observed.hits == (live == &hit ? graph.keys : 0));
    g_fill(live);
    g_model += population(observed.executed);
    model_compare(live);
}

static void g_run(int fd, const char *phase, LiveRun *live)
{
    char *argv[] = {g_runner, "--root", workspace, "build", "--events", NULL};
    char path[FS_PATH];
    unsigned i;
    g_enter(phase);
    NEED(!faccessat(fd, "output/.kiln", F_OK, 0) == (live == &hit));
    for (i = 0; i < g_n; ++i) {
        NEED(fs_location(&graph.rule[i].outputs[0], path) == FS_OK);
        NEED(!faccessat(fd, path, F_OK, 0) == (live == &hit));
    }
    g_start(argv);
    ++g_runs;
    if (g_got.ms > g_slowest)
        g_slowest = g_got.ms;
    g_check(live);
    if (live->executed && live->peak > g_top[g_k])
        g_top[g_k] = live->peak;
    for (i = 0; i < g_n; ++i) {
        NEED(fs_location(&graph.rule[i].outputs[0], path) == FS_OK);
        exact_file(fd, path, output[i], strlen(output[i]));
    }
}

/* The three runs of `cases`, with a runner. */
static void g_case(void)
{
    int left, right;
    g_build();
    left = new_tree();
    g_run(left, "cold run of the runner", &cold);
    input.prior = expected_run.store;
    g_run(left, "second run of the runner", &hit);
    memset(&input.prior, 0, sizeof(input.prior));
    right = new_tree();
    g_run(right, "clean run of the runner", &clean);
    same_outputs(left, right, &graph, &cold, &clean);
    same_outputs(left, right, &graph, &hit, &clean);
    NEED(!close(left) && !close(right));
}

static void g_matrix(unsigned n, unsigned k, unsigned mask)
{
    const unsigned before = accepted;
    g_n = n;
    g_k = k;
    g_mask = mask;
    cold.status = hit.status = clean.status = RUN_OK;
    cold.starts = hit.starts = clean.starts = 0;
    cold.executed = hit.executed = clean.executed = 0;
    cold.hits = hit.hits = clean.hits = 0;
    cold.visits[0] = hit.visits[0] = clean.visits[0] = 0;
    g_enter(G_INSIDE);
    relation(n, k, mask);
    if (accepted != before)
        g_case();
}

static void g_setup(char **argv)
{
    char *self = realpath(argv[0], NULL);
    g_langc = argv[1];
    combine(g_home, sizeof(g_home), argv[3], "graphs90.XXXXXX");
    NEED(self && mkdtemp(g_home));
    combine(g_plan, sizeof(g_plan), g_home, "plan.kiln");
    combine(g_tcc, sizeof(g_tcc), g_home, G_CC);
    combine(g_log, sizeof(g_log), g_home, "compiler-starts");
    NEED(!symlink(self, g_tcc) && !setenv(G_REAL, argv[2], 1) && !setenv(G_LOG, g_log, 1));
    free(self);
    base = g_home;
    progress = open(base, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    NEED(progress >= 0);
    tools = test_tree(base);
    cc = copy_tool(tools, "build/test-tool", "/tools/cc");
}

static int g_drop(const char *path, const struct stat *st, int kind, struct FTW *where)
{
    (void)st;
    (void)kind;
    (void)where;
    return remove(path);
}

/* The totals of the domain: n * (graphs with n) is 82 for each k. g_tools is
   the number of start events in the replies of the runners. The tool itself
   keeps no count, so this is not an independent count of its starts. */
static void g_totals(void)
{
    struct stat st;
    unsigned i, j;
    NEED(accepted == G_MADE && g_made == G_MADE && g_runs == 3 * G_MADE);
    NEED(!stat(g_log, &st) && st.st_size == G_MADE);
    for (i = 0; i < G_MADE; ++i)
        for (j = 0; j < i; ++j)
            NEED(strcmp(g_digest[i].hex, g_digest[j].hex));
    NEED(predictions == 3 * G_MADE && comparisons == 6 * G_MADE);
    NEED(real_starts == 246 && clean_starts == 246);
    NEED(g_tools == g_model && g_model == real_starts + clean_starts);
    NEED(g_top[1] == 1 && g_top[2] == 2 && g_top[3] >= 2);
    NEED(waitpid(-1, NULL, WNOHANG) < 0 && errno == ECHILD);
}

int main(int argc, char **argv)
{
    static const unsigned dags[] = {1, 1, 3, 25};
    const char *name = strrchr(argv[0], '/');
    const unsigned long from = g_now();
    unsigned n, k, m;
    if (name && !strcmp(name + 1, G_CC))
        return g_compiler(argv);
    if (argc == 5)
        g_control = argv[4];
    if (argc < 4 || argc > 5 ||
        (*g_control && strcmp(g_control, "plan") && strcmp(g_control, "field"))) {
        fputs("usage: native-runners LANGC TCC WORK [plan|field]\n", stderr);
        return 2;
    }
    NEED(!atexit(g_context));
    g_enter("setup");
    g_setup(argv);
    for (n = 0; n <= 3; ++n) {
        for (k = 1; k <= 3; ++k) {
            const unsigned before = accepted;
            for (m = 0; m < BIT(n * n); ++m)
                g_matrix(n, k, m);
            NEED(accepted - before == dags[n]);
        }
        printf("s10 runners n=%u: %u graphs at each k=1/2/3\n", n, dags[n]);
        fflush(stdout);
    }
    g_enter("totals");
    g_totals();
    NEED(!close(tools) && !close(progress));
    NEED(!nftw(g_home, g_drop, 16, FTW_DEPTH | FTW_PHYS));
    g_phase = "";
    printf("s10 runners: ok (%u graphs, %u compiler starts, %u different runners, %u runner runs, "
           "%u start events in the replies, peak %u/%u/%u at k=1/2/3, slowest run %lu ms, "
           "total %lu ms)\n",
           accepted / 3, g_made, g_made, g_runs, g_tools, g_top[1], g_top[2], g_top[3],
           g_slowest, g_now() - from);
    return 0;
}
