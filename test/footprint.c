/* Instrument the runner's actual allocation in this test binary.
   Keep one report alive at a time. Child memory is separate. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include "domain.h"
#include "observe.h"
#include <sys/resource.h>
#include <sys/wait.h>
#ifdef __APPLE__
/* The system malloc header includes Mach pragmas that TinyCC
   rejects under -Werror. Use the malloc_size declaration alone. */
extern size_t malloc_size(const void *ptr);
#elif defined(__linux__)
#include <malloc.h>
#endif

static size_t held, high, distance;
static uintptr_t top;
static unsigned blocks, samples;

static size_t extent(void *p, size_t requested)
{
    size_t n = requested;
#ifdef __APPLE__
    n = malloc_size(p);
#elif defined(__linux__)
    n = malloc_usable_size(p);
#endif
    NEED(n >= requested);
    return n;
}

static void *measured(size_t count, size_t unit)
{
    void *p;
    NEED(unit && count <= (size_t)-1 / unit);
    p = calloc(count, unit);
    NEED(p && !held);
    held = extent(p, count * unit);
    if (held > high)
        high = held;
    ++blocks;
    return p;
}

static void returned(void *p)
{
    NEED(p && held);
    free(p);
    held = 0;
}

#define calloc measured
#define free returned
#include "../src/runner.c"
#undef free
#undef calloc

static void measure(RunPhase point, unsigned key)
{
    char marker;
    uintptr_t here = (uintptr_t)&marker;
    size_t used = here > top ? here - top : top - here;
    NEED(used < RUN_STACK);
    if (used > distance)
        distance = used;
    ++samples;
    (void)point;
    (void)key;
}

static size_t peak_bytes(void)
{
    struct rusage use;
    NEED(!getrusage(RUSAGE_SELF, &use));
#ifdef __APPLE__
    return use.ru_maxrss;
#else
    return (size_t)use.ru_maxrss * 1024;
#endif
}

static int full(int argc, char **argv)
{
    unsigned char data[ACT_BYTES];
    int i;
    NEED(argc == 17);
    memset(data, 'x', sizeof(data));
    for (i = 1; i <= 8; ++i) {
        exact_file(AT_FDCWD, argv[i], "A", 1);
        put_bytes(AT_FDCWD, argv[i + 8], "A", 1);
    }
    NEED(fs_bytes(1, data, sizeof(data)) == FS_OK);
    NEED(fs_bytes(2, data, sizeof(data)) == FS_OK);
    return 0;
}

static void fill_graph(BuildGraph *g, Digest image, unsigned k)
{
    unsigned i, j;
    BuildIssue issue;
    g->worker_cap = g->capacity = g->count = 8;
    g->workers = k;
    for (i = 0; i < 8; ++i) {
        BuildRule *r = &g->rule[i];
        char path[64];
        action(r, image, "");
        r->cmd.argc = 0;
        r->cmd.stdout_cap = r->cmd.stderr_cap = ACT_BYTES;
        r->cmd.envc = 8;
        for (j = 0; j < 8; ++j) {
            snprintf(r->cmd.env[j].name, BUILD_NAME + 1, "NAME%u", j);
            strcpy(r->cmd.env[j].value, "set");
            snprintf(path, sizeof(path), "src/in%u", j);
            argument(r, ARG_READ, path, 1);
        }
        for (j = 0; j < 8; ++j) {
            snprintf(path, sizeof(path), "obj/slot%u/file%u", i, j);
            argument(r, ARG_WRITE, path, 0);
        }
    }
    NEED(build_graph(g, &issue) == BUILD_OK && g->keys == 255);
}

static Digest prior[8];

static void sample(const char *base, unsigned k)
{
    volatile sig_atomic_t stop = 0;
    BuildTree tree;
    static PlanRequest request;
    BuildGraph *g = &request.graph;
    int root = test_tree(base);
    Digest image = copy_tool(root, "build/footprint", "/tools/cc");
    unsigned i, j;
    size_t n, allocated, before, after;
    Prediction p;
    RunOptions o = {0};
    LiveRun *r;
    high = distance = blocks = samples = 0;
    fill_graph(g, image, k);
    for (i = 0; i < 8; ++i) {
        char path[32];
        snprintf(path, sizeof(path), "source/src/in%u", i);
        put_bytes(root, path, "A", 1);
    }
    NEED(runner_bound(g, &n));
    o.stop = &stop;
    o.repeat = 1;
    o.phase = measure;
    before = peak_bytes();
    r = calloc(1, sizeof(*r));
    NEED(r && tree_open(&tree, workspace, TREE_QUERY) == FS_OK);
    predict_files(&tree, g, &o, r);
    NEED(!r->count && !r->starts && r->prediction.will == 255);
    p = r->prediction;
    tree_close(&tree);
    NEED(tree_open(&tree, workspace, TREE_BUILD) == FS_OK);
    execute_files(&tree, g, &o, r);
    tree_close(&tree);
    after = peak_bytes();
    NEED(r->status == RUN_OK && r->starts == 16 && r->executed == 255);
    bounds(g, &p, r);
    NEED(audit_events(g, r) == 65 && r->child_peak == k);
    NEED(!held && blocks == 1 && distance && samples);
    NEED(high >= k * sizeof(Worker) && high <= k * RUN_WORKER);
    allocated = FIXED_BYTES - sizeof(*r) + extent(r, sizeof(*r)) + high;
    NEED(r->storage <= allocated && allocated <= n - RUN_STACK);
    NEED(allocated + distance <= n);
    printf("s7 memory k=%u layout=%lu allocated=%lu stack_sample=%lu samples=%u "
           "charged=%lu bound=%lu process_peak_before=%lu after=%lu\n", k,
           (unsigned long)r->storage, (unsigned long)allocated, (unsigned long)distance,
           samples, (unsigned long)(allocated + RUN_STACK), (unsigned long)n,
           (unsigned long)before, (unsigned long)after);
    for (i = 0; i < 8; ++i) {
        const LiveStep *s = &r->step[i];
        Digest digest;
        sha3_256(digest.hex, "A", 1);
        NEED(s->result.out.count == ACT_BYTES && s->result.err.count == ACT_BYTES);
        NEED(s->row.count == 8 && s->row.inputs == 8 && s->row.envc == 8);
        if (k == 1)
            prior[i] = s->row.key;
        else
            NEED(!strcmp(s->row.key.hex, prior[i].hex));
        for (j = 0; j < 8; ++j) {
            char path[64];
            snprintf(path, sizeof(path), "output/obj/slot%u/file%u", i, j);
            NEED(!strcmp(digest.hex, s->row.outputs[j].digest.hex));
            exact_file(root, path, "A", 1);
        }
    }
    NEED(!close(root) && waitpid(-1, NULL, WNOHANG) < 0 && errno == ECHILD);
    free(r);
}

int main(int argc, char **argv)
{
    char start;
    if (!strcmp(argv[0], "/tools/cc"))
        return full(argc, argv);
    NEED(argc == 2);
    top = (uintptr_t)&start;
    printf("s7 layout: fixed %lu report %lu request %lu worker %lu job %lu record %lu "
           "proc %lu stream %lu event %lu\n", (unsigned long)FIXED_BYTES,
           (unsigned long)sizeof(LiveRun), (unsigned long)sizeof(PlanRequest),
           (unsigned long)sizeof(Worker), (unsigned long)sizeof(ActionJob),
           (unsigned long)sizeof(ActionRecord), (unsigned long)sizeof(Proc),
           (unsigned long)sizeof(ProcStream), (unsigned long)sizeof(RunEvent));
    sample(argv[1], 1);
    sample(argv[1], 8);
    puts("s7 allocation: ok (2 predictions, 32 starts, 130 boundaries, 128 output checks)");
    return 0;
}
