/* Real starts, independent clean directories and the two B13 inclusions. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include "domain.h"

#include <sys/wait.h>
#include <time.h>

static const char *base;
static BuildGraph g;
static RunOptions options;
static volatile sig_atomic_t stop;
static LiveRun dry, actual, clean, clean_dry;
static Digest cc;
static int root;
static char live[1024];
static unsigned cases, comparisons, starts, reference_starts, failures, repeats;
static unsigned witnessed, expected_witnesses, kinds;
static ActionRecord previous[BUILD_SLOTS];
static unsigned damaged;

static void fresh_tree(unsigned count, unsigned workers)
{
    if (root >= 0)
        NEED(!close(root));
    root = test_tree(base);
    strcpy(live, workspace);
    cc = copy_tool(root, "build/test-tool", "/tools/cc");
    memset(&g, 0, sizeof(g));
    memset(previous, 0, sizeof(previous));
    g.worker_cap = g.capacity = BUILD_SLOTS;
    g.count = count;
    g.workers = workers;
    options = (RunOptions){0};
    options.stop = &stop;
    stop = 0;
}

static void mirror(int target, const char *path, int tool)
{
    Digest d;
    FsCode code = fs_digest(root, path, &d);
    if (code == FS_NOT_FOUND)
        return;
    NEED(code == FS_OK);
    NEED(fs_copy(root, path, target, path, tool ? 0700 : 0600, &d) == FS_OK);
}

static void snapshot(int dest)
{
    unsigned i, j;
    for (i = 0; i < g.count; ++i) {
        const BuildCmd *c = &g.rule[i].cmd;
        char path[FS_PATH];
        snprintf(path, sizeof(path), "bin%s", c->tool.path);
        mirror(dest, path, 1);
        for (j = 0; j < c->argc; ++j) {
            const BuildArg *a = &c->args[j];
            if ((a->kind == ARG_READ || a->kind == ARG_DISCOVER) && a->loc.source) {
                NEED(fs_location(&a->loc, path) == FS_OK);
                mirror(dest, path, 0);
            }
        }
    }
}

static void predict(const char *dir, LiveRun *report)
{
    BuildTree tree;
    NEED(tree_open(&tree, dir, 0) == FS_OK);
    predict_files(&tree, &g, &options, report);
    partition(&g, &report->prediction);
    NEED(!report->executed && !report->starts);
    tree_close(&tree);
}

static void build(const char *dir, LiveRun *report)
{
    BuildTree tree;
    unsigned i;
    NEED(tree_open(&tree, dir, 1) == FS_OK);
    execute_files(&tree, &g, &options, report);
    for (i = 0; i < 2 * BUILD_SLOTS; ++i) {
        char work[32];
        snprintf(work, sizeof(work), "work.%u", i);
        NEED(faccessat(tree.state, work, F_OK, 0) && errno == ENOENT);
    }
    NEED(faccessat(tree.state, "pending", F_OK, 0) && errno == ENOENT);
    tree_close(&tree);
}

/* The test keeps its own history of successful visits. Sample file
   damage before the runner can repair it. */
static void before_visit(void)
{
    unsigned i, j;
    damaged = 0;
    for (i = 0; i < g.count; ++i)
        for (j = 0; j < previous[i].count; ++j) {
            char path[160];
            Digest d;
            const Digest *wanted = &previous[i].outputs[j].digest;
            snprintf(path, sizeof(path), "output/.kiln/content/%s", wanted->hex);
            if (fs_digest(root, path, &d) != FS_OK || strcmp(d.hex, wanted->hex))
                damaged |= BIT(i);
        }
}

static const char *value(const ActionRecord *row, const char *name)
{
    unsigned i;
    for (i = 0; i < row->envc; ++i)
        if (!strcmp(row->env[i].name, name))
            return row->env[i].digest.hex;
    return "";
}

static void evidence(const LiveRun *plan, const LiveRun *report, int fresh)
{
    unsigned i;
    for (i = 0; i < g.count; ++i) {
        const Explanation *why = &report->step[i].reason;
        const ActionRecord *old = &previous[i], *now = &report->step[i].row;
        const BuildTool *tool = &g.rule[i].cmd.tool;
        const char *a = "", *b = "";
        if (!(report->executed & BIT(i)))
            continue;
        if (plan->prediction.will & BIT(i)) {
            const Explanation *known = &plan->step[i].reason;
            NEED(known->kind == why->kind && !strcmp(known->name, why->name));
            NEED(!strcmp(known->old.hex, why->old.hex) && !strcmp(known->now.hex, why->now.hex));
        }
        if (options.force || !tool->deterministic) {
            NEED(why->kind == WHY_FORCE && !strcmp(why->name, tool->path));
        } else if (fresh || !old->count) {
            NEED(why->kind == WHY_NONE_FOUND);
        } else if (why->kind == WHY_NONE_FOUND) {
            NEED((damaged & BIT(i)) && !strcmp(old->snapshot.hex, now->snapshot.hex));
        } else {
            unsigned j;
            switch (why->kind) {
            case WHY_TOOL:
                NEED(!strcmp(why->name, tool->path));
                a = old->tool.hex;
                b = tool->digest.hex;
                break;
            case WHY_COMMAND:
                NEED(!strcmp(old->tool.hex, now->tool.hex));
                a = old->pattern.hex;
                b = now->pattern.hex;
                break;
            case WHY_ENV:
                NEED(!strcmp(old->pattern.hex, now->pattern.hex));
                a = value(old, why->name);
                b = value(now, why->name);
                break;
            case WHY_SOURCE: case WHY_DISCOVERY: case WHY_UPSTREAM:
                NEED(!strcmp(old->command.hex, now->command.hex));
                NEED(old->inputs == now->inputs);
                for (j = 0; j < now->inputs; ++j) {
                    const Location *loc = &now->reads[j].loc;
                    char path[FS_PATH];
                    NEED(fs_location(loc, path) == FS_OK);
                    if (strcmp(path, why->name))
                        continue;
                    NEED(same_location(&old->reads[j].loc, loc));
                    NEED((why->kind == WHY_UPSTREAM) == !loc->source);
                    NEED((why->kind == WHY_DISCOVERY) == !!(now->candidates & BIT(j)));
                    if (!loc->source) {
                        unsigned n;
                        NEED(build_owner(&g, loc, &n) == (int)why->owner);
                        NEED(report->done & BIT(why->owner));
                        NEED(!strcmp(report->step[why->owner].row.outputs[n].digest.hex,
                                     now->reads[j].digest.hex));
                    }
                    a = old->reads[j].digest.hex;
                    b = now->reads[j].digest.hex;
                    break;
                }
                NEED(j < now->inputs);
                break;
            default: NEED(0);
            }
            NEED(strcmp(a, b));
        }
        NEED(!strcmp(why->old.hex, a) && !strcmp(why->now.hex, b));
        kinds |= BIT(why->kind);
        ++witnessed;
    }
}

static void compare_clean(void)
{
    int copy = test_tree(base);
    snapshot(copy);
    predict(workspace, &clean_dry);
    NEED(faccessat(copy, "output/.kiln", F_OK, 0) && errno == ENOENT);
    build(workspace, &clean);
    bounds(&g, &clean_dry.prediction, &clean);
    evidence(&clean_dry, &clean, 1);
    expected_witnesses += population(clean.executed);
    same_outputs(root, copy, &g, &actual, &clean);
    reference_starts += clean.starts;
    ++comparisons;
    NEED(!close(copy));
}

static void check_run(ActionStatus result, unsigned will, unsigned may, unsigned ran)
{
    BuildIssue issue;
    unsigned i;
    NEED(build_graph(&g, &issue) == BUILD_OK);
    before_visit();
    predict(live, &dry);
    NEED(dry.prediction.will == will && dry.prediction.may == may);
    build(live, &actual);
    if (actual.status != result || actual.executed != ran)
        fprintf(stderr, "case %u expected %u/%u got %u/%u\n",
                cases + 1, result, ran, actual.status, actual.executed);
    NEED(actual.status == result && actual.executed == ran);
    NEED(actual.prediction.will == dry.prediction.will);
    NEED(actual.prediction.may == dry.prediction.may);
    NEED(actual.prediction.hit == dry.prediction.hit);
    NEED(actual.prediction.blocked == dry.prediction.blocked);
    bounds(&g, &dry.prediction, &actual);
    evidence(&dry, &actual, 0);
    expected_witnesses += population(actual.executed);
    starts += actual.starts;
    repeats += actual.starts - population(actual.executed);
    ++cases;
    if (result != RUN_OK)
        ++failures;
    if (result != RUN_INTERRUPT)
        compare_clean();
    for (i = 0; i < g.count; ++i)
        if (actual.done & BIT(i))
            previous[i] = actual.step[i].row;
}

static void why(unsigned i, FileReason reason, const char *name)
{
    const Explanation *e = &actual.step[i].reason;
    NEED(e->kind == reason);
    if (name)
        NEED(!strcmp(e->name, name));
    if (reason != WHY_NONE_FOUND && reason != WHY_FORCE && reason != WHY_HIT)
        NEED(strcmp(e->old.hex, e->now.hex));
    if (!(dry.prediction.may & BIT(i))) {
        const Explanation *before = &dry.step[i].reason;
        NEED(before->kind == e->kind && !strcmp(before->name, e->name));
        NEED(!strcmp(before->old.hex, e->old.hex) && !strcmp(before->now.hex, e->now.hex));
    }
}

static void change(const char *path, const char *bytes)
{
    put_bytes(root, path, bytes, strlen(bytes));
}

static void diamond(void)
{
    const char *outputs[] = {"obj/a", "obj/b", "obj/c", "obj/d"};
    BuildRule *r = g.rule;
    unsigned i;
    for (i = 0; i < 4; ++i)
        action(&r[i], cc, i == 1 || i == 2 ? "overlap" : "copy");
    argument(&r[0], ARG_READ, "src/seed", 1);
    argument(&r[1], ARG_READ, "obj/a", 0);
    argument(&r[1], ARG_READ, "src/comment", 1);
    argument(&r[2], ARG_READ, "obj/a", 0);
    argument(&r[3], ARG_READ, "obj/b", 0);
    argument(&r[3], ARG_READ, "obj/c", 0);
    for (i = 0; i < 4; ++i)
        argument(&r[i], ARG_WRITE, outputs[i], 0);
    change("source/src/seed", "A");
    change("source/src/comment", "B#before");
}

static void ticks(unsigned i, unsigned long long *start, unsigned long long *end)
{
    const ProcStream *s = &actual.step[i].result.out;
    char buf[96] = {0};
    NEED(s->count && s->count < sizeof(buf));
    memcpy(buf, s->bytes, s->count);
    NEED(sscanf(buf, "%llu %llu", start, end) == 2 && *start < *end);
}

static void orders(void)
{
    static const BuildPlan plans[] = {
        {4, {1, 2, 4, 8}}, {4, {1, 4, 2, 8}}, {3, {1, 6, 8}}
    };
    static const char *const order[] = {
        "+0-0+1-1+2-2+3-3", "+0-0+2-2+1-1+3-3", "+0-0+1+2-1-2+3-3"
    };
    static LiveRun first;
    int initial = -1;
    unsigned t;
    for (t = 0; t < 3; ++t) {
        unsigned long long bs, be, cs, ce;
        fresh_tree(4, t == 2 ? 2 : 1);
        diamond();
        options.control = &plans[t];
        check_run(RUN_OK, 1, 14, 15);
        NEED(actual.starts == 4 && actual.trace.peak == g.workers);
        NEED(!strcmp(actual.visits, order[t]));
        exact_file(root, "output/obj/d", "ABA", 3);
        ticks(1, &bs, &be);
        ticks(2, &cs, &ce);
        if (t == 0) {
            NEED(be <= cs);
            initial = dup(root);
            NEED(initial >= 0);
            first = actual;
        } else {
            if (t == 1)
                NEED(ce <= bs);
            else
                NEED(cs < be && bs < ce);
            same_outputs(root, initial, &g, &actual, &first);
            NEED(!memcmp(&first.trace.trace, &actual.trace.trace, sizeof(Summary)));
        }
    }
    NEED(!close(initial));
    /* Keep the S6 edit history on its original serial order. In
       particular, a cold failure of b precedes any admission of c. */
    options.control = &plans[0];
}

static void edits(void)
{
    Location b = path_of("obj/b", 0), src = path_of("src/comment", 1);
    Digest next;
    struct timespec times[] = {{1, 0}, {2, 0}};
    unsigned i;
    check_run(RUN_OK, 0, 0, 0);
    NEED(actual.hits == 15 && !actual.starts);
    NEED(impact_files(&g, &b) == 8 && impact_files(&g, &src) == 10);
    NEED(impact_files(&g, &g.rule[0].outputs[0]) == 14);
    NEED(impact_files(&g, &g.rule[3].outputs[0]) == 0);
    NEED(impact_files(&g, &g.rule[0].cmd.args[1].loc) == 15);
    change("source/src/comment", "B#edited");
    check_run(RUN_OK, 2, 8, 2);
    why(1, WHY_SOURCE, "source/src/comment");
    why(3, WHY_HIT, NULL);
    exact_file(root, "output/obj/d", "ABA", 3);
    change("source/src/comment", "C#edited");
    check_run(RUN_OK, 2, 8, 10);
    why(1, WHY_SOURCE, "source/src/comment");
    why(3, WHY_UPSTREAM, "output/obj/b");
    NEED(actual.step[3].reason.owner == 1);
    exact_file(root, "output/obj/d", "ACA", 3);
    NEED(!utimensat(root, "source/src/seed", times, 0));
    NEED(!utimensat(root, "source/src/comment", times, 0));
    NEED(!utimensat(root, "output/obj/b", times, 0));
    NEED(!utimensat(root, "bin/tools/cc", times, 0));
    check_run(RUN_OK, 0, 0, 0);
    NEED(!actual.starts);
    NEED(!unlinkat(root, "output/obj/a", 0));
    change("output/obj/b", "stale");
    check_run(RUN_OK, 0, 0, 0);
    exact_file(root, "output/obj/a", "A", 1);
    exact_file(root, "output/obj/b", "AC", 2);
    next = copy_tool(root, "build/test-tool2", "/tools/cc");
    NEED(strcmp(next.hex, cc.hex));
    check_run(RUN_TOOL, 0, 0, 0);
    NEED(dry.prediction.blocked == 15);
    for (i = 0; i < 4; ++i)
        g.rule[i].cmd.tool.digest = next;
    check_run(RUN_OK, 1, 14, 15);
    for (i = 0; i < 4; ++i) {
        why(i, WHY_TOOL, "/tools/cc");
        NEED(!strcmp(actual.step[i].reason.old.hex, cc.hex));
        NEED(!strcmp(actual.step[i].reason.now.hex, next.hex));
    }
    strcpy(g.rule[1].cmd.args[0].loc.path, "fail");
    check_run(RUN_EXIT, 2, 8, 2);
    NEED(!(actual.done & 10) && actual.step[1].result.detail == 7);
    exact_file(root, "output/obj/b", "AC", 2);
    exact_file(root, "output/obj/d", "ACA", 3);
    strcpy(g.rule[1].cmd.args[0].loc.path, "overlap");
    check_run(RUN_OK, 0, 0, 0);
}

static void one(void)
{
    fresh_tree(1, 1);
    action(&g.rule[0], cc, "copy");
    argument(&g.rule[0], ARG_READ, "src/data", 1);
    argument(&g.rule[0], ARG_WRITE, "obj/out", 0);
    change("source/src/data", "A");
}

static void history(void)
{
    Digest a, b;
    BuildCmd *c = &g.rule[0].cmd;
    one();
    g.count = 2;
    g.rule[1] = g.rule[0];
    check_run(RUN_OK, 1, 0, 1);
    NEED(g.keys == 1 && g.key[1] == 0 && actual.starts == 1);
    NEED(live_outputs(&g, &actual, 0) == live_outputs(&g, &actual, 1));
    why(0, WHY_NONE_FOUND, NULL);
    a = actual.step[0].row.key;
    g.count = 1;
    change("source/src/data", "B");
    check_run(RUN_OK, 1, 0, 1);
    why(0, WHY_SOURCE, "source/src/data");
    b = actual.step[0].row.key;
    NEED(strcmp(a.hex, b.hex));
    change("source/src/data", "A");
    check_run(RUN_OK, 0, 0, 0);
    NEED(!strcmp(a.hex, actual.step[0].row.key.hex) && actual.hits == 1);
    exact_file(root, "output/obj/out", "A", 1);
    options.force = 1;
    check_run(RUN_OK, 1, 0, 1);
    why(0, WHY_FORCE, "/tools/cc");
    options.force = 0;
    ++c->seconds;
    check_run(RUN_OK, 1, 0, 1);
    why(0, WHY_COMMAND, NULL);
    c->envc = 1;
    strcpy(c->env[0].name, "MODE");
    strcpy(c->env[0].value, "first");
    check_run(RUN_OK, 1, 0, 1);
    why(0, WHY_ENV, "MODE");
    strcpy(c->env[0].value, "second");
    check_run(RUN_OK, 1, 0, 1);
    why(0, WHY_ENV, "MODE");
    c->tool.deterministic = 0;
    check_run(RUN_OK, 1, 0, 1);
    check_run(RUN_OK, 1, 0, 1);
    why(0, WHY_FORCE, "/tools/cc");
}

static void discovery(void)
{
    BuildRule *r = g.rule;
    Digest first;
    fresh_tree(1, 1);
    action(r, cc, "headers");
    argument(r, ARG_READ, "src/select", 1);
    argument(r, ARG_DISCOVER, "src/x", 1);
    argument(r, ARG_DISCOVER, "src/y", 1);
    argument(r, ARG_WRITE, "obj/file", 0);
    change("source/src/select", "src/x\n");
    change("source/src/x", "X");
    change("source/src/y", "Y");
    check_run(RUN_OK, 1, 0, 1);
    NEED(actual.step[0].row.found == 2);
    first = actual.step[0].row.key;
    check_run(RUN_OK, 0, 0, 0);
    NEED(!strcmp(first.hex, actual.step[0].row.key.hex));
    change("source/src/x", "XX");
    check_run(RUN_OK, 1, 0, 1);
    why(0, WHY_DISCOVERY, "source/src/x");
    exact_file(root, "output/obj/file", "XX", 2);
    change("source/src/select", "src/y\n");
    check_run(RUN_OK, 1, 0, 1);
    NEED(actual.step[0].row.found == 4);
    exact_file(root, "output/obj/file", "Y", 1);
    change("source/src/x", "XXX");
    check_run(RUN_OK, 1, 0, 1);
    why(0, WHY_DISCOVERY, "source/src/x");
    NEED(!unlinkat(root, "source/src/y", 0));
    check_run(RUN_DISCOVERY, 1, 0, 1);
    why(0, WHY_DISCOVERY, "source/src/y");
    exact_file(root, "output/obj/file", "Y", 1);
    change("source/src/select", "");
    check_run(RUN_OK, 1, 0, 1);
    NEED(actual.step[0].row.found == 0);
    exact_file(root, "output/obj/file", "", 0);
    change("source/src/select", "src/unknown\n");
    check_run(RUN_DISCOVERY, 1, 0, 1);
    check_run(RUN_DISCOVERY, 1, 0, 1);
    exact_file(root, "output/obj/file", "", 0);
    change("source/src/select", "src/x\n");
    check_run(RUN_OK, 1, 0, 1);
    NEED(strcmp(first.hex, actual.step[0].row.key.hex));
    exact_file(root, "output/obj/file", "XXX", 3);
}

static void faults(void)
{
    static const char *const mode[] = {"leak", "omit", "fail", "vary"};
    static const ActionStatus status[] = {RUN_UNDECLARED, RUN_MISSING, RUN_EXIT, RUN_DIFFER};
    unsigned i;
    one();
    NEED(!unlinkat(root, "source/src/data", 0));
    check_run(RUN_FILE, 0, 0, 0);
    NEED(dry.prediction.blocked == 1 && dry.step[0].error == FS_NOT_FOUND);
    change("source/src/data", "A");
    options.repeat = 1;
    check_run(RUN_OK, 1, 0, 1);
    NEED(actual.starts == 2);
    check_run(RUN_OK, 0, 0, 0);
    NEED(!actual.starts);
    for (i = 0; i < 4; ++i) {
        strcpy(g.rule[0].cmd.args[0].loc.path, mode[i]);
        check_run(status[i], 1, 0, 1);
        NEED(actual.starts == (i == 3 ? 2 : 1));
        NEED(!live_outputs(&g, &actual, 0));
        NEED(!actual.done);
        exact_file(root, "output/obj/out", "A", 1);
        check_run(status[i], 1, 0, 1);
        strcpy(g.rule[0].cmd.args[0].loc.path, "copy");
        check_run(RUN_OK, 0, 0, 0);
    }
}

static void more_files(void)
{
    char file[160];
    Digest d;
    one();
    g.rule[0].outputs[0] = g.rule[0].cmd.args[2].loc = path_of(".KiLn/log", 0);
    check_run(RUN_FILE, 0, 0, 0);
    NEED(dry.prediction.blocked == 1 && dry.step[0].error == FS_OUTSIDE);
    g.rule[0].outputs[0] = g.rule[0].cmd.args[2].loc = path_of("obj/out", 0);
    check_run(RUN_OK, 1, 0, 1);
    d = actual.step[0].row.outputs[0].digest;
    snprintf(file, sizeof(file), "output/.kiln/content/%s", d.hex);
    change(file, "unusable");
    check_run(RUN_OK, 1, 0, 1);
    why(0, WHY_NONE_FOUND, NULL);
    exact_file(root, file, "A", 1);
    NEED(!renameat(root, "output/.kiln", root, "previous"));
    check_run(RUN_OK, 1, 0, 1);
    why(0, WHY_NONE_FOUND, NULL);
    check_run(RUN_OK, 0, 0, 0);
    change("bin/tools/cc", "No executable format");
    NEED(!fchmodat(root, "bin/tools/cc", 0700, 0));
    NEED(fs_digest(root, "bin/tools/cc", &g.rule[0].cmd.tool.digest) == FS_OK);
    check_run(RUN_SPAWN, 1, 0, 0);
    NEED(actual.step[0].result.tag == PROC_FAULT && actual.step[0].result.detail == FS_IO);
    exact_file(root, "output/obj/out", "A", 1);
    g.rule[0].cmd.tool.digest = copy_tool(root, "build/test-tool", "/tools/cc");
    check_run(RUN_OK, 0, 0, 0);
}

static void process_faults(void)
{
    BuildCmd *cmd = &g.rule[0].cmd;
    unsigned limit;
    one();
    limit = cmd->seconds;
    check_run(RUN_OK, 1, 0, 1);
    strcpy(cmd->args[0].loc.path, "signal");
    check_run(RUN_SIGNAL, 1, 0, 1);
    NEED(actual.step[0].result.tag == PROC_SIGNAL && actual.step[0].result.detail == SIGTERM);
    NEED(actual.step[0].result.out.count == 3 && actual.step[0].result.err.count == 4);
    strcpy(cmd->args[0].loc.path, "pause");
    cmd->seconds = 1;
    check_run(RUN_TIMEOUT, 1, 0, 1);
    NEED(actual.step[0].result.tag == PROC_TIMEOUT && actual.step[0].result.out.count == 7);
    NEED(!memcmp(actual.step[0].result.out.bytes, "running", 7));
    cmd->stdout_cap = 6;
    check_run(RUN_OVER, 1, 0, 1);
    NEED(actual.step[0].result.tag == PROC_OVER && !actual.step[0].result.out.count);
    exact_file(root, "output/obj/out", "A", 1);
    cmd->seconds = limit;
    cmd->stdout_cap = 256;
    strcpy(cmd->args[0].loc.path, "copy");
    check_run(RUN_OK, 0, 0, 0);
    strcpy(cmd->args[0].loc.path, "a b");
    argument(&g.rule[0], ARG_LITERAL, "contract", 0);
    cmd->envc = 2;
    strcpy(cmd->env[0].name, "ONLY");
    strcpy(cmd->env[0].value, "one two");
    strcpy(cmd->env[1].name, "TZ");
    strcpy(cmd->env[1].value, "UTC");
    check_run(RUN_OK, 1, 0, 1);
    exact_file(root, "output/obj/out", "OKA", 3);
    why(0, WHY_COMMAND, NULL);
}

/* Two distinct actions have the same bytes. Repair by the first
   must not retroactively change a known miss for the second. */
static void shared_content(void)
{
    char content[160];
    Digest d;
    unsigned i;
    fresh_tree(2, 1);
    change("source/src/data", "shared");
    for (i = 0; i < 2; ++i) {
        action(&g.rule[i], cc, "copy");
        argument(&g.rule[i], ARG_READ, "src/data", 1);
        argument(&g.rule[i], ARG_WRITE, i ? "obj/b" : "obj/a", 0);
    }
    check_run(RUN_OK, 3, 0, 3);
    NEED(strcmp(actual.step[0].row.key.hex, actual.step[1].row.key.hex));
    sha3_256(d.hex, "shared", 6);
    snprintf(content, sizeof(content), "output/.kiln/content/%s", d.hex);
    exact_file(root, content, "shared", 6);
    NEED(!unlinkat(root, content, 0));
    check_run(RUN_OK, 3, 0, 3);
    why(0, WHY_NONE_FOUND, NULL);
    why(1, WHY_NONE_FOUND, NULL);
    exact_file(root, content, "shared", 6);
    check_run(RUN_OK, 0, 0, 0);
    NEED(actual.hits == 3);
    puts("s6 shared content: ok (2 keys, 1 missing blob, 2 known misses, 2 later hits)");
}

static void nested_outputs(void)
{
    unsigned n;
    for (n = 0; n < 2; ++n) {
        fresh_tree(2, 1);
        action(&g.rule[n], cc, "nodeA");
        action(&g.rule[1-n], cc, "nodeB");
        argument(&g.rule[n], ARG_WRITE, "obj/one", 0);
        argument(&g.rule[1-n], ARG_WRITE, "obj/one/two", 0);
        check_run(RUN_FILE, 0, 0, 0);
        NEED(dry.prediction.blocked == 3 && actual.error == FS_NOT_DIR);
        NEED(!actual.starts && !actual.done);
        NEED(faccessat(root, "output/obj/one", F_OK, 0) && errno == ENOENT);
    }
    puts("s6 destinations: ok (2 orders, nested outputs blocked before launch)");
}

static void binding_faults(void)
{
    BuildIssue issue;
    int folded;
    one();
    NEED(!symlinkat("../../source/src/data", root, "output/obj/out"));
    NEED(build_graph(&g, &issue) == BUILD_OK);
    predict(live, &dry);
    NEED(dry.prediction.blocked == 1 && dry.step[0].error == FS_OUTSIDE);
    build(live, &actual);
    NEED(actual.status == RUN_FILE && actual.error == FS_OUTSIDE && !actual.starts);
    bounds(&g, &dry.prediction, &actual);
    exact_file(root, "source/src/data", "A", 1);
    NEED(!unlinkat(root, "output/obj/out", 0));
    check_run(RUN_OK, 1, 0, 1);
    fresh_tree(2, 1);
    folded = !faccessat(root, "output/OBJ", F_OK, 0);
    action(&g.rule[0], cc, "nodeA");
    action(&g.rule[1], cc, "nodeB");
    argument(&g.rule[0], ARG_WRITE, "obj/first", 0);
    argument(&g.rule[1], ARG_WRITE, "OBJ/second", 0);
    if (folded) {
        check_run(RUN_FILE, 0, 0, 0);
        NEED(dry.prediction.blocked == 3 && actual.error == FS_OUTSIDE);
        g.rule[1].outputs[0] = g.rule[1].cmd.args[1].loc = path_of("obj/FIRST", 0);
        check_run(RUN_FILE, 0, 0, 0);
        NEED(dry.prediction.blocked == 3 && actual.error == FS_OUTSIDE);
    }
    g.rule[1].outputs[0] = g.rule[1].cmd.args[1].loc = path_of("obj/second", 0);
    check_run(RUN_OK, 3, 0, 3);
    printf("s6 bindings: ok (1 output link blocked before launch, case aliases %s)\n",
           folded ? "blocked" : "distinct on this volume");
}

static void journal_faults(void)
{
    unsigned i;
    BuildTree tree;
    const char *const files[] = {"output/.kiln/pending", "output/.kiln/committed"};
    one();
    check_run(RUN_OK, 1, 0, 1);
    for (i = 0; i < 2; ++i) {
        change(files[i], "damaged");
        predict(live, &dry);
        NEED(dry.prediction.blocked == 1 && dry.step[0].status == RUN_CACHE);
        NEED(dry.step[0].error == FS_IO);
        exact_file(root, files[i], "damaged", 7);
        NEED(tree_open(&tree, live, TREE_BUILD) == FS_OK);
        execute_files(&tree, &g, &options, &actual);
        NEED(actual.status == RUN_CACHE && actual.error == FS_IO && !actual.starts);
        NEED(!actual.done && !actual.hits && !actual.executed);
        bounds(&g, &dry.prediction, &actual);
        tree_close(&tree);
        exact_file(root, files[i], "damaged", 7);
        exact_file(root, "output/obj/out", "A", 1);
        NEED(!renameat(root, files[i], root, i ? "damaged.commit" : "damaged.intent"));
        check_run(RUN_OK, 0, 0, 0);
    }
    puts("s6 journal: ok (2 injected corrupt records, 2 blocked predictions, 0 starts)");
}

static void stop_now(int sig)
{
    (void)sig;
    stop = 1;
}

static void interruptions(void)
{
    static const BuildPlan together = {1, {3}};
    struct sigaction handler = {0};
    unsigned k;
    handler.sa_handler = stop_now;
    sigemptyset(&handler.sa_mask);
    NEED(!sigaction(SIGINT, &handler, NULL));
    for (k = 1; k <= 2; ++k) {
        int status;
        pid_t watcher;
        unsigned i;
        fresh_tree(2, k);
        if (k == 2)
            options.control = &together;
        for (i = 0; i < 2; ++i) {
            action(&g.rule[i], cc, "overlap");
            argument(&g.rule[i], ARG_WRITE, i ? "obj/b" : "obj/a", 0);
        }
        watcher = fork();
        NEED(watcher >= 0);
        if (!watcher) {
            struct timespec delay = {0, 1000000};
            for (i = 0; i < 5000; ++i) {
                if (!faccessat(root, "output/.kiln/work.0/out/output/obj/a", F_OK, 0) &&
                    (k == 1 || !faccessat(root, "output/.kiln/work.1/out/output/obj/b", F_OK, 0))) {
                    _exit(kill(getppid(), SIGINT) == 0 ? 0 : 1);
                }
                nanosleep(&delay, NULL);
            }
            _exit(2);
        }
        check_run(RUN_INTERRUPT, 3, 0, k == 1 ? 1 : 3);
        NEED(waitpid(watcher, &status, 0) == watcher && !status);
        NEED(!!(dry.prediction.will & ~actual.executed) == (k == 1));
        NEED(actual.starts == k && !actual.done);
        NEED(!strcmp(actual.visits, k == 1 ? "+0" : "+0+1"));
        NEED(faccessat(root, "output/obj/a", F_OK, 0) && errno == ENOENT);
        NEED(faccessat(root, "output/obj/b", F_OK, 0) && errno == ENOENT);
        stop = 0;
        check_run(RUN_OK, 3, 0, 3);
    }
}

int main(int argc, char **argv)
{
    NEED(argc == 2);
    base = argv[1];
    root = -1;
    nested_outputs();
    shared_content();
    more_files();
    binding_faults();
    journal_faults();
    process_faults();
    orders();
    edits();
    history();
    discovery();
    faults();
    interruptions();
    NEED(!close(root));
    NEED(waitpid(-1, NULL, WNOHANG) < 0 && errno == ECHILD);
    NEED(witnessed == expected_witnesses);
    NEED(witnessed == 171 && reference_starts == 110);
    NEED(cases == 75 && failures == 25 && comparisons == 73);
    NEED(starts == 72 && repeats == 3);
    NEED(kinds == BIT(WHY_FORCE + 1) - BIT(WHY_NONE_FOUND));
    printf("s6 reasons: ok (%u action decisions, all 8 miss reasons)\n", witnessed);
    printf("s6 files: ok (%u cases, %u faults, %u clean comparisons, "
           "%u predictions, %u starts including %u repeats, %u clean starts)\n",
           cases, failures, comparisons, cases + comparisons, starts, repeats, reference_starts);
    puts("s6 bounds: A B A = run run hit, interrupted will=3 executed=1/3, recovery=3/3");
    return 0;
}
