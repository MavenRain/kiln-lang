/* Enumerate labelled relations, including loops and the empty relation.
   The oracle uses boolean closure and concatenation of known bytes. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#ifdef S10_NATIVE
/* The core text of a runner takes the place of its units in the link, so
   this file can call the static decoder. Three of its static names are also
   names of this file. */
#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#define KILN_NATIVE 1
#define progress core_progress
#define word core_word
#define schedule core_schedule
#include "core-text.c"
#undef progress
#undef word
#undef schedule
#include "s10/table.h"
#endif
#include "domain.h"

#include <sys/wait.h>

#ifdef S7_WORKERS
#include "observe.h"
#define SLICE "s7"
static unsigned cuts, peak, changes, different;
static ModelResult observed;
#else
#define SLICE "s6"
#endif
#ifdef S10_NATIVE
#undef SLICE
#define SLICE "s10"
#endif

static const char *base;
static int tools, progress;
static Digest cc;
static unsigned pairs, accepted, refused, predictions, comparisons, real_starts, clean_starts;
static unsigned right_checks, cold_checks, hit_checks;
static volatile sig_atomic_t stop;
static BuildGraph graph;
static BuildPlan order;
static ModelInput input;
static ModelResult expected_run;
static LiveRun dry, cold, hit, clean;
static char word[4 * BUILD_SLOTS + 1], output[4][16];
static const char *const names[] = {"obj/a", "obj/b", "obj/c", "obj/d"};
static const char *const modes[] = {"nodeA", "nodeB", "nodeC", "nodeD"};

static void checkpoint(unsigned n, unsigned k, unsigned mask)
{
    char text[256];
    int used = snprintf(text, sizeof(text),
                        "n=%u k=%u matrix=%u pairs=%u accepted=%u cyclic=%u "
                        "predictions=%u comparisons=%u starts=%u clean=%u\n",
                        n, k, mask, pairs, accepted, refused, predictions,
                        comparisons, real_starts, clean_starts);
    NEED(used > 0 && used < (int)sizeof(text));
    NEED(fs_store(progress, SLICE "-graphs.progress", text, used) == FS_OK);
}

static int new_tree(void)
{
    int fd = test_tree(base);
    NEED(!linkat(tools, "bin/tools/cc", fd, "bin/tools/cc", 0));
    return fd;
}

#ifdef S10_NATIVE
static PlanRequest given, decoded;
static PlanTable table, again;
static unsigned taken, barred;

/* Encode `graph` with table.h and decode the bytes as a runner does. The
   result is that of the decoder. Each field of the table must come back,
   also when the decoder refuses the graph. The copy has the exact size, so
   a checked build sees a read after its end. */
static int through_table(void)
{
    static char target[MAX_NAME + 1];
    const BuildGraph *g = &decoded.graph;
    unsigned char *copy;
    unsigned i;
    int ok;
    memset(&given, 0, sizeof(given));
    memcpy(&given.graph, &graph, sizeof(graph));
    given.target = "graph";
    for (i = 0; i < graph.count; ++i)
        strcpy(given.name[i], names[i]);
    want_plan(&table, &given);
#ifdef S10_FAULT
    /* The low byte of stderr_cap in slot 0. */
    if (graph.count)
        table.bytes[table.list[0].word - 4] ^= 1;
#endif
    copy = malloc(table.count);
    NEED(copy);
    memcpy(copy, table.bytes, table.count);
    memset(&decoded, 0, sizeof(decoded));
    memset(target, 0, sizeof(target));
    ok = plan_decode(copy, table.count, &decoded, target);
    free(copy);
    NEED(decoded.target == target && !strcmp(target, given.target));
    NEED(g->count == graph.count && g->capacity == graph.capacity);
    NEED(g->workers == graph.workers && g->worker_cap == graph.worker_cap);
    for (i = 0; i < graph.count; ++i) {
        NEED(!strcmp(decoded.name[i], names[i]));
        NEED(same_action(&g->rule[i], &graph.rule[i]));
    }
    want_plan(&again, &decoded);
    NEED(again.count == table.count && !memcmp(again.bytes, table.bytes, table.count));
    return ok;
}

/* One cold build through the entry of a runner, with the present table. */
static void native_build(void)
{
    char *argv[] = {"runner", "--root", workspace, "build", NULL};
    int fd = new_tree(), status;
    unsigned i;
    pid_t pid;
    NEED(faccessat(fd, "output/.kiln", F_OK, 0) && errno == ENOENT);
    fflush(stdout);
    pid = fork();
    NEED(pid >= 0);
    if (!pid) {
        int sink = open("/dev/null", O_WRONLY);
        _exit(sink < 0 || dup2(sink, 1) != 1 ? 99 :
              native_main(4, argv, table.bytes, table.count));
    }
    NEED(waitpid(pid, &status, 0) == pid);
    NEED(WIFEXITED(status) && !WEXITSTATUS(status));
    for (i = 0; i < graph.count; ++i) {
        char path[FS_PATH];
        NEED(fs_location(&graph.rule[i].outputs[0], path) == FS_OK);
        exact_file(fd, path, output[i], strlen(output[i]));
    }
    NEED(!close(fd));
}

#endif
static void model_compare(const LiveRun *live)
{
    unsigned i;
    NEED(live->status == RUN_OK && live->done == graph.keys);
#ifdef S7_WORKERS
    /* Replay the actual visits. Also keep the independent result
       for the fixed order and compare both stores and projections. */
    NEED(model_run(&graph, &input, live->visits, &observed));
    NEED(model_equal(&observed.store, &expected_run.store));
    NEED(!memcmp(&observed.trace, &expected_run.trace, sizeof(Summary)));
    NEED(observed.executed == expected_run.executed && observed.hits == expected_run.hits);
    NEED(observed.finished == expected_run.finished && !observed.failed && !observed.blocked);
    expected_run = observed;
    changes += strcmp(live->visits, word) != 0;
    cuts += audit_events(&graph, live);
    if (live->child_peak > peak)
        peak = live->child_peak;
#else
    NEED(!strcmp(live->visits, word));
#endif
    NEED(!expected_run.failed && !expected_run.blocked);
    NEED(expected_run.finished == live->done && expected_run.hits == live->hits);
    NEED(expected_run.executed == live->executed);
    NEED(expected_run.trace.starts == live->trace.trace.starts);
    NEED(expected_run.trace.finishes == live->trace.trace.finishes);
    NEED(expected_run.peak == (live->executed ? live->trace.peak : 0));
    for (i = 0; i < graph.count; ++i) {
        const ModelEntry *e = model_outputs(&graph, &expected_run.store, i);
        const ActionRecord *r = live_outputs(&graph, live, i);
        unsigned j;
        NEED(expected_run.trace.seen[i] == live->trace.trace.seen[i]);
        NEED(expected_run.trace.seen[i] == graph.needs[i]);
        NEED(e && r && e->inputs == r->inputs && e->count == r->count);
        NEED(!strcmp(e->key.hex, r->key.hex) && !strcmp(e->command.hex, r->command.hex));
        NEED(!strcmp(e->tool.hex, r->tool.hex));
        for (j = 0; j < r->inputs; ++j) {
            NEED(same_location(&e->reads[j].loc, &r->reads[j].loc));
            NEED(!strcmp(e->reads[j].digest.hex, r->reads[j].digest.hex));
        }
        NEED(r->count == 1 && same_location(&e->outputs[0].loc, &r->outputs[0].loc));
        NEED(!strcmp(e->outputs[0].digest.hex, r->outputs[0].digest.hex));
        if (live->hits & BIT(i)) {
            NEED(expected_run.reason[i].kind == HIT && live->step[i].reason.kind == WHY_HIT);
        } else {
            NEED(expected_run.reason[i].kind == NO_ENTRY);
            NEED(live->step[i].reason.kind == WHY_NONE_FOUND);
        }
    }
    ++comparisons;
}

static void compare_one(int fd, const char *dir, LiveRun *live, unsigned roots, int reuse)
{
    BuildTree tree;
    RunOptions opts = {0, 0, &stop, &order};
    Prediction p;
    unsigned i;
#ifdef S7_WORKERS
    opts.control = NULL;
#endif
    NEED(tree_open(&tree, dir, 0) == FS_OK);
    predict_files(&tree, &graph, &opts, &dry);
    NEED(!dry.executed && !dry.starts);
    tree_close(&tree);
    if (!reuse)
        NEED(faccessat(fd, "output/.kiln", F_OK, 0) && errno == ENOENT);
    NEED(model_predict(&graph, &input, &p));
    NEED(!p.blocked && p.will == (reuse ? 0 : roots));
    NEED(p.may == (reuse ? 0 : graph.keys ^ roots));
    NEED(p.hit == (reuse ? graph.keys : 0));
    NEED(p.will == dry.prediction.will && p.may == dry.prediction.may);
    NEED(p.hit == dry.prediction.hit && p.blocked == dry.prediction.blocked);
    ++predictions;
    NEED(model_run(&graph, &input, word, &expected_run));
    NEED(tree_open(&tree, dir, 1) == FS_OK);
    execute_files(&tree, &graph, &opts, live);
    tree_close(&tree);
    bounds(&graph, &p, live);
    NEED(live->starts == (reuse ? 0 : graph.count));
    if (live == &clean)
        clean_starts += live->starts;
    else
        real_starts += live->starts;
    model_compare(live);
    for (i = 0; i < graph.count; ++i) {
        char path[FS_PATH];
        NEED(fs_location(&graph.rule[i].outputs[0], path) == FS_OK);
        exact_file(fd, path, output[i], strlen(output[i]));
    }
}

static void cases(unsigned roots)
{
    int left = new_tree(), right;
    compare_one(left, workspace, &cold, roots, 0);
    input.prior = expected_run.store;
    compare_one(left, workspace, &hit, roots, 1);
    memset(&input.prior, 0, sizeof(input.prior));
    right = new_tree();
    compare_one(right, workspace, &clean, roots, 0);
    same_outputs(left, right, &graph, &cold, &clean);
    ++cold_checks;
    same_outputs(left, right, &graph, &hit, &clean);
    ++hit_checks;
#ifdef S7_WORKERS
    different += strcmp(cold.visits, clean.visits) != 0;
    NEED(!memcmp(&cold.trace.trace, &clean.trace.trace, sizeof(Summary)));
    NEED(!memcmp(&hit.trace.trace, &clean.trace.trace, sizeof(Summary)));
#endif
    NEED(!close(left) && !close(right));
}

/* Supply one fixed rank order to both runs. It is a witness, not a
   search over the worker schedules already enumerated by S5. */
static void schedule(unsigned n, unsigned k, const unsigned *parents)
{
    unsigned done = 0, rank = 0, cursor = 0;
    order.count = 0;
    while (done != graph.keys) {
        unsigned ready = 0, i;
        for (i = 0; i < n; ++i)
            if (!(done & BIT(i)) && !(parents[i] & ~done))
                ready |= BIT(i);
        NEED(ready && rank < n);
        while (ready) {
            unsigned batch = 0, size = 0;
            for (i = 0; i < n && size < k; ++i) {
                ModelFile *file;
                unsigned j;
                if (!(ready & BIT(i)))
                    continue;
                NEED(graph.rank[i] == rank);
                word[cursor++] = '+';
                word[cursor++] = '0' + i;
                batch |= BIT(i);
                ++size;
                output[i][0] = 'A' + i;
                output[i][1] = 0;
                for (j = 0; j < n; ++j) {
                    if (!(parents[i] & BIT(j)))
                        continue;
                    NEED(strlen(output[i]) + strlen(output[j]) < sizeof(output[i]));
                    strcat(output[i], output[j]);
                }
                input.outcome[i].status = SUCCESS;
                input.outcome[i].count = 1;
                file = &input.outcome[i].writes[0];
                file->loc = path_of(names[i], 0);
                sha3_256(file->digest.hex, output[i], strlen(output[i]));
            }
            order.batch[order.count++] = batch;
            done |= batch;
            ready &= ~batch;
            for (i = 0; i < n; ++i)
                if (batch & BIT(i)) {
                    word[cursor++] = '-';
                    word[cursor++] = '0' + i;
                }
        }
        ++rank;
    }
    word[cursor] = 0;
}

static void relation(unsigned n, unsigned k, unsigned mask)
{
    unsigned parents[4], past[4], roots = 0, cycle = 0, i, j, full = BIT(n) - 1;
    BuildIssue issue;
    BuildFault code;
    ++pairs;
    memset(&graph, 0, sizeof(graph));
    graph.count = graph.capacity = n;
    graph.workers = graph.worker_cap = k;
    for (i = 0; i < n; ++i) {
        BuildRule *r = &graph.rule[i];
        action(r, cc, modes[i]);
        past[i] = parents[i] = (mask >> (i * n)) & full;
        if (!parents[i])
            roots |= BIT(i);
        for (j = 0; j < n; ++j)
            if (parents[i] & BIT(j))
                argument(r, ARG_READ, names[j], 0);
        argument(r, ARG_WRITE, names[i], 0);
    }
    for (j = 0; j < n; ++j)
        for (i = 0; i < n; ++i)
            if (past[i] & BIT(j))
                past[i] |= past[j];
    for (i = 0; i < n; ++i)
        cycle |= past[i] & BIT(i);
    code = build_graph(&graph, &issue);
    if (cycle) {
        BuildPlan plan;
        NEED(code == BUILD_CYCLE && issue.length && issue.length <= n);
        NEED(!build_plan(&graph, &plan));
        for (i = 0; i < issue.length; ++i) {
            unsigned from = issue.loop[i], to = issue.loop[(i + 1) % issue.length];
            NEED(from < n && to < n && (parents[to] & BIT(from)));
            NEED(!strcmp(issue.via[i], names[from]));
        }
#ifdef S10_NATIVE
        /* The bytes are correct, so the cycle is the cause of the refusal. */
        NEED(!through_table());
        NEED(build_graph(&decoded.graph, &issue) == BUILD_CYCLE);
        ++barred;
#endif
        ++refused;
        return;
    }
    NEED(code == BUILD_OK && graph.keys == full);
#ifdef S10_NATIVE
    NEED(through_table() && decoded.graph.keys == graph.keys);
    for (i = 0; i < n; ++i) {
        NEED(decoded.graph.key[i] == graph.key[i]);
        NEED(decoded.graph.needs[i] == graph.needs[i]);
        NEED(decoded.graph.rank[i] == graph.rank[i]);
    }
    /* From here on, `graph` is the decoded graph. */
    memcpy(&graph, &decoded.graph, sizeof(graph));
    ++taken;
#endif
    for (i = 0; i < n; ++i) {
        unsigned future = 0;
        NEED(graph.needs[i] == parents[i]);
        for (j = 0; j < n; ++j)
            if (past[j] & BIT(i))
                future |= BIT(j);
        NEED(impact_files(&graph, &graph.rule[i].outputs[0]) == future);
        ++right_checks;
    }
    schedule(n, k, parents);
    cases(roots);
#ifdef S10_NATIVE
    if (taken == 1719)
        native_build();
#endif
    ++accepted;
    if (accepted % 10 == 0)
        checkpoint(n, k, mask);
}

int main(int argc, char **argv)
{
    static const unsigned dags[] = {1, 1, 3, 25, 543};
    unsigned n, k, m;
    NEED(argc == 2);
    base = argv[1];
    progress = open(base, O_RDONLY | O_DIRECTORY);
    NEED(progress >= 0);
    tools = test_tree(base);
    cc = copy_tool(tools, "build/test-tool", "/tools/cc");
    checkpoint(0, 0, 0);
    for (n = 0; n <= 4; ++n) {
        for (k = 1; k <= 3; ++k) {
            unsigned before = accepted, bad = refused;
            for (m = 0; m < BIT(n * n); ++m)
                relation(n, k, m);
            NEED(accepted - before == dags[n] && refused - bad == BIT(n * n) - dags[n]);
        }
        printf(SLICE " n=%u: %u matrices, %u acyclic at each k=1/2/3\n", n, BIT(n*n), dags[n]);
    }
    NEED(accepted == 1719 && refused == 196482 && pairs == 198201);
    NEED(predictions == 5157 && comparisons == 5157);
    NEED(real_starts == 6762 && clean_starts == 6762 && right_checks == 6762);
    NEED(cold_checks == accepted && hit_checks == accepted);
    NEED(waitpid(-1, NULL, WNOHANG) < 0 && errno == ECHILD);
    checkpoint(4, 3, 65535);
    NEED(!close(tools) && !close(progress));
#ifdef S7_WORKERS
    NEED(cuts == 86301 && peak == 3);
    printf("s7 visits: ok (%u boundaries, peak %u, %u orders differ from fixed, "
           "%u cold orders differ from clean, %u paired model runs)\n",
           cuts, peak, changes, different, comparisons);
#endif
#ifdef S10_NATIVE
    NEED(taken == 1719 && barred == 196482);
    printf("s10 tables: ok (%u accepted graphs decoded, %u cyclic graphs refused, "
           "1 build through native_main)\n", taken, barred);
#endif
    printf(SLICE " graphs: ok (%u pairs, %u acyclic, %u cyclic, %u impact checks)\n",
           pairs, accepted, refused, right_checks);
    printf(SLICE " comparisons: ok (%u file predictions and runs, %u model comparisons, "
           "%u cold and %u hit comparisons to clean, %u + %u real starts)\n",
           predictions, comparisons, cold_checks, hit_checks, real_starts, clean_starts);
    return 0;
}
