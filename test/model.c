/* Pure action tests. Each scenario supplies a snapshot, explicit results
   and an event word. No tool, blob or file in the graph is opened. */
#define main kiln_main
#include "../src/main.c"
#undef main

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned runs, sweeps, dag, cyclic, orders, forecasts;
static BuildGraph g;
static BuildIssue issue;
static ModelInput in;
static ModelResult actual, saved;
static ModelStore cold;

static void require(int ok, const char *what, unsigned line)
{
    if (!ok) {
        fprintf(stderr, "s5 model line %u: %s (graph %u, order %u)\n",
                line, what, sweeps, orders);
        exit(1);
    }
}

#define NEED(x) require((x), #x, __LINE__)
#define BIT(i) (1u << (i))

static Digest content(const char *bytes)
{
    Digest d;
    sha3_256(d.hex, bytes, strlen(bytes));
    return d;
}

static int same(Digest x, Digest y)
{
    return !strcmp(x.hex, y.hex);
}

static Location address(const char *path, int source)
{
    Location x = {0};
    NEED(strlen(path) < sizeof(x.path));
    strcpy(x.path, path);
    x.source = source;
    return x;
}

static void argument(BuildRule *r, ArgKind kind, Location loc)
{
    unsigned i = r->cmd.argc++;
    NEED(i < BUILD_ARGS);
    r->cmd.args[i].kind = kind;
    r->cmd.args[i].loc = loc;
}

static void result(unsigned i, Location where, const char *bytes)
{
    ModelOutcome *o = &in.outcome[i];
    unsigned j = o->count++;
    NEED(j < BUILD_OUTPUTS);
    o->writes[j].loc = where;
    o->writes[j].digest = content(bytes);
}

static void sample(unsigned n, unsigned k)
{
    unsigned i;
    memset(&g, 0, sizeof(g));
    memset(&in, 0, sizeof(in));
    g.count = g.capacity = n;
    g.workers = g.worker_cap = k;
    for (i = 0; i < n; ++i) {
        BuildRule *r = &g.rule[i];
        char out[] = "obj/a.o";
        out[4] += i;
        r->outputs[0] = address(out, 0);
        r->count = 1;
        strcpy(r->cmd.tool.path, "/tools/cc");
        r->cmd.tool.digest = content("cc");
        r->cmd.tool.deterministic = 1;
        r->cmd.cwd = address("obj/work", 0);
        r->cmd.seconds = 30;
        r->cmd.stdout_cap = 1024;
        r->cmd.stderr_cap = 512;
        argument(r, ARG_WRITE, r->outputs[0]);
        result(i, r->outputs[0], out);
    }
}

static void reads(unsigned i, unsigned j)
{
    argument(&g.rule[i], ARG_READ, g.rule[j].outputs[0]);
}

static void diamond(unsigned k)
{
    unsigned i;
    sample(4, k);
    reads(1, 0);
    reads(2, 0);
    reads(3, 1);
    reads(3, 2);
    in.count = 2;
    in.source[0].loc = address("src/seed.c", 1);
    in.source[0].digest = content("seed");
    in.source[1].loc = address("src/comment.c", 1);
    in.source[1].digest = content("return;");
    for (i = 0; i < 2; ++i)
        argument(&g.rule[i], ARG_READ, in.source[i].loc);
    strcpy(g.rule[3].cmd.tool.path, "/tools/ld");
    g.rule[3].cmd.tool.digest = content("ld");
    NEED(build_graph(&g, &issue) == BUILD_OK);
    NEED(g.keys == 15 && g.rank[0] == 0 && g.rank[1] == 1 &&
         g.rank[2] == 1 && g.rank[3] == 2);
}

static Prediction forecast(void)
{
    Prediction pre;
    NEED(model_predict(&g, &in, &pre));
    NEED(!(pre.will & pre.may) && !(pre.hit & (pre.will | pre.may)));
    NEED(!(pre.blocked & (pre.will | pre.may | pre.hit)));
    NEED((pre.blocked | pre.will | pre.may | pre.hit) == g.keys);
    ++forecasts;
    return pre;
}

static void execute(const char *word, Prediction pre)
{
    unsigned started;
    NEED(model_run(&g, &in, word, &actual));
    started = actual.executed;
    NEED(!(pre.will & ~started));
    NEED(!(started & ~(pre.will | pre.may)));
    NEED(actual.peak <= g.workers);
    NEED(actual.finished == (actual.executed | actual.hits));
    NEED(!(actual.hits & actual.executed));
    NEED(actual.failed == (actual.failed & actual.executed));
    NEED((actual.finished | actual.blocked) == g.keys);
    NEED(!(actual.finished & actual.blocked));
}

static void domain(const char *word, unsigned will, unsigned may,
                   unsigned ran, unsigned hits)
{
    Prediction p = forecast();
    NEED(p.will == will && p.may == may && p.hit == (g.keys & ~(will | may)));
    execute(word, p);
    NEED(actual.executed == ran && actual.hits == hits);
    ++runs;
}

static const char *abc = "+0-0+1-1+2-2+3-3";
static const char *acb = "+0-0+2-2+1-1+3-3";
static const char *wide = "+0-0+1+2-2-1+3-3";

static void orders_and_cutoff(void)
{
    unsigned i;
    diamond(2);
    domain(abc, 1, 14, 15, 0);
    NEED(actual.peak == 1 && !actual.failed);
    saved = actual;
    cold = actual.store;
    domain(acb, 1, 14, 15, 0);
    NEED(actual.peak == 1 && !memcmp(&actual.trace, &saved.trace, sizeof(Summary)));
    NEED(model_equal(&cold, &actual.store));
    domain(wide, 1, 14, 15, 0);
    NEED(actual.peak == 2 && !memcmp(&actual.trace, &saved.trace, sizeof(Summary)));
    NEED(model_equal(&cold, &actual.store));
    NEED(actual.trace.seen[3] == 6 && actual.trace.seen[2] == 1);
    diamond(1);
    domain(abc, 1, 14, 15, 0);
    NEED(actual.peak == 1 && model_equal(&cold, &actual.store));
    NEED(!model_run(&g, &in, wide, &actual));
    diamond(2);
    in.prior = cold;
    in.source[1].time++;
    domain(wide, 0, 0, 0, 15);
    NEED(model_equal(&cold, &actual.store));
    in.source[1].digest = content("/* comment */ return;");
    domain(wide, 2, 8, 2, 13);
    NEED(actual.reason[1].kind == SOURCE_CHANGED);
    NEED(!strcmp(actual.reason[1].name, "src/comment.c"));
    NEED(actual.reason[3].kind == HIT);
    NEED(same(actual.store.entry[3].key, cold.entry[3].key));
    NEED(same(actual.store.entry[1].outputs[0].digest, cold.entry[1].outputs[0].digest));
    NEED(!same(actual.store.entry[1].key, cold.entry[1].key));
    in.prior = actual.store;
    for (i = 0; i < 3; ++i)
        g.rule[i].cmd.tool.digest = content("cc2");
    NEED(build_graph(&g, &issue) == BUILD_OK);
    domain(wide, 1, 14, 7, 8);
    for (i = 0; i < 3; ++i) {
        NEED(actual.reason[i].kind == TOOL_CHANGED);
        NEED(!strcmp(actual.reason[i].name, "/tools/cc"));
        NEED(same(actual.reason[i].old, content("cc")));
        NEED(same(actual.reason[i].now, content("cc2")));
    }
    in.prior = actual.store;
    in.source[1].digest = content("return 1;");
    in.outcome[1].writes[0].digest = content("new b");
    in.outcome[3].writes[0].digest = content("new d");
    domain(abc, 2, 8, 10, 5);
    NEED(actual.reason[3].kind == UPSTREAM_CHANGED);
    saved = actual;
    memset(&in.prior, 0, sizeof(in.prior));
    domain(acb, 1, 14, 15, 0);
    NEED(model_equal(&saved.store, &actual.store));
}

/* Follow the same parse, import, check and plan path as the CLI. Only the
   closed graph and its plan can cross the lifetime of the source. */
static void load_target(const char *path, const char *name, unsigned laws)
{
    PlanRequest plan = {0};
    File file = {0};
    char *bytes = malloc(MAX_BYTES + 1), *text = malloc(MAX_BYTES);
    size_t size;
    plan.target = name;
    file.plan = &plan;
    file.arena = calloc(MAX_SLOTS, sizeof(Slot));
    NEED(bytes && text && file.arena);
    NEED(read_source(&file, path, bytes) && parse(&file));
    NEED(print_file(&file, text, &size) && file.external);
    check_project(&file, path, ":memory:");
    NEED(!file.error.code && plan.found && file.parsed == file.typed && file.laws == laws);
    g = plan.graph;
    NEED(plan.steps.count == (g.count == 4 ? 3 : 1));
    free(file.arena);
    free(bytes);
    free(text);
}

static Digest combine(Digest first, Digest second)
{
    char pair[2 * HASH_LEN + 1];
    strcpy(pair, first.hex);
    strcat(pair, second.hex);
    return content(pair);
}

static void checked_targets(void)
{
    Digest a, b, c, d;
    unsigned i;
    diamond(2);
    load_target("test/s5/diamond.kiln", "all", 2);
    NEED(g.count == 4 && g.keys == 15 && g.workers == 2 && g.needs[3] == 6);
    NEED(!strcmp(g.rule[3].outputs[0].path, "obj/app"));
    NEED(g.rule[2].cmd.envc == 1 && !strcmp(g.rule[2].cmd.env[0].name, "LANG"));
    NEED(!strcmp(g.rule[2].cmd.env[0].value, "C"));
    NEED(!strcmp(g.rule[2].cmd.cwd.path, "obj/work") && g.rule[2].cmd.seconds == 30);
    NEED(g.rule[2].cmd.stdout_cap == 1024 && g.rule[2].cmd.stderr_cap == 512);
    a = combine(g.rule[0].cmd.tool.digest, in.source[0].digest);
    b = combine(a, in.source[1].digest);
    c = combine(a, a);
    d = combine(b, c);
    in.outcome[0].writes[0].digest = a;
    in.outcome[1].writes[0].digest = b;
    in.outcome[2].writes[0].digest = c;
    in.outcome[3].writes[0].digest = d;
    in.outcome[3].writes[0].loc = address("obj/app", 0);
    domain(abc, 1, 14, 15, 0);
    NEED(!actual.failed && same(actual.store.entry[3].outputs[0].digest, d));
    NEED(actual.store.entry[1].inputs == 2 && same(actual.store.entry[1].reads[0].digest, a));
    NEED(same(actual.store.entry[1].reads[1].digest, in.source[1].digest));
    NEED(actual.store.entry[2].inputs == 1 && same(actual.store.entry[2].reads[0].digest, a));
    NEED(actual.store.entry[3].inputs == 2 && same(actual.store.entry[3].reads[0].digest, b));
    NEED(same(actual.store.entry[3].reads[1].digest, c));
    saved = actual;
    domain(acb, 1, 14, 15, 0);
    NEED(model_equal(&actual.store, &saved.store));
    domain(wide, 1, 14, 15, 0);
    NEED(model_equal(&actual.store, &saved.store));
    in.prior = actual.store;
    load_target("test/s5/reversed.kiln", "app", 1);
    domain("+3-3+1+2-1-2+0-0", 0, 0, 0, 15);
    for (i = 0; i < 4; ++i)
        NEED(same(actual.store.entry[i].key, saved.store.entry[3-i].key));
    in.prior = actual.store;
    load_target("test/s5/alias.kiln", "both", 1);
    domain("+0-0", 0, 0, 0, 1);
    NEED(model_outputs(&g, &actual.store, 0) == model_outputs(&g, &actual.store, 1));
    NEED(same(actual.store.entry[0].outputs[0].digest, a));
    for (i = 1; i < BUILD_SLOTS; ++i)
        NEED(!actual.store.entry[i].present);
}

static void failures_and_aliases(void)
{
    ModelOutcome good;
    sample(2, 1);
    g.rule[1] = g.rule[0];
    NEED(build_graph(&g, &issue) == BUILD_OK);
    NEED(g.keys == 1 && g.key[0] == 0 && g.key[1] == 0);
    domain("+0-0", 1, 0, 1, 0);
    NEED(!actual.failed && actual.store.entry[0].present);
    NEED(model_outputs(&g, &actual.store, 0) == model_outputs(&g, &actual.store, 1));
    NEED(!model_run(&g, &in, "+0-0+1-1", &actual));
    g.rule[1].cmd.seconds++;
    NEED(build_graph(&g, &issue) == BUILD_DUP_OUTPUT);
    NEED(issue.a == 0 && issue.b == 1 && !strcmp(issue.loc, "obj/a.o"));
    sample(2, 1);
    reads(0, 1);
    reads(1, 0);
    NEED(build_graph(&g, &issue) == BUILD_CYCLE);
    NEED(issue.length == 2 && issue.loop[0] == 0 && issue.loop[1] == 1);
    diamond(2);
    good = in.outcome[0];
    result(0, address("obj/leak", 0), "bad");
    domain(wide, 1, 14, 1, 0);
    NEED(actual.failed == 1 && actual.blocked == 14);
    NEED(actual.status[0] == UNDECLARED_WRITE && !actual.store.entry[0].present);
    in.outcome[0] = good;
    in.outcome[0].count = 0;
    domain(abc, 1, 14, 1, 0);
    NEED(actual.status[0] == MISSING_OUTPUT && !actual.store.entry[0].present);
    in.outcome[0] = good;
    in.outcome[0].status = INTERRUPTED;
    domain(wide, 1, 14, 1, 0);
    NEED(actual.status[0] == INTERRUPTED && !actual.store.entry[0].present);
    in.prior = actual.store;
    in.outcome[0] = good;
    domain(wide, 1, 14, 15, 0);
    NEED(model_equal(&cold, &actual.store));
    in.prior = cold;
    in.source[0].digest = content("changed");
    in.outcome[0].status = TOOL_FAILED;
    domain(abc, 1, 14, 1, 0);
    NEED(actual.status[0] == TOOL_FAILED && model_equal(&cold, &actual.store));
}

static void publication(void)
{
    ModelFile first;
    Location log = address("obj/a.log", 0);
    sample(2, 1);
    g.rule[0].outputs[g.rule[0].count++] = log;
    argument(&g.rule[0], ARG_WRITE, log);
    argument(&g.rule[1], ARG_READ, log);
    reads(1, 0);
    argument(&g.rule[1], ARG_READ, log);
    NEED(build_graph(&g, &issue) == BUILD_OK && g.needs[1] == 1);
    first = in.outcome[0].writes[0];
    domain("+0-0+1-1", 1, 2, 1, 0);
    NEED(actual.status[0] == MISSING_OUTPUT && !actual.store.entry[0].present);
    result(0, first.loc, "again");
    domain("+0-0+1-1", 1, 2, 1, 0);
    NEED(actual.status[0] == DUPLICATE_WRITE && !actual.store.entry[0].present);
    in.outcome[0].writes[1] = first;
    in.outcome[0].writes[0].loc = log;
    in.outcome[0].writes[0].digest = content("log");
    domain("+0-0+1-1", 1, 2, 3, 0);
    NEED(!actual.failed && actual.store.entry[0].count == 2);
    NEED(same(actual.store.entry[0].outputs[0].digest, first.digest));
    NEED(same(actual.store.entry[0].outputs[1].digest, content("log")));
    NEED(actual.store.entry[1].inputs == 3);
    NEED(same(actual.store.entry[1].reads[0].digest, content("log")));
    NEED(same(actual.store.entry[1].reads[1].digest, first.digest));
    NEED(same(actual.store.entry[1].reads[2].digest, content("log")));
    in.prior = actual.store;
    domain("+0-0+1-1", 0, 0, 0, 3);
    NEED(model_equal(&in.prior, &actual.store));
}

static void command_changes(void)
{
    BuildCmd *cmd, initial;
    unsigned change;
    sample(1, 1);
    cmd = &g.rule[0].cmd;
    argument(&g.rule[0], ARG_LITERAL, address("a", 0));
    argument(&g.rule[0], ARG_LITERAL, address("bc", 0));
    cmd->envc = 1;
    strcpy(cmd->env[0].name, "CONFIG");
    strcpy(cmd->env[0].value, "on");
    initial = *cmd;
    NEED(build_graph(&g, &issue) == BUILD_OK);
    domain("+0-0", 1, 0, 1, 0);
    NEED(actual.reason[0].kind == NO_ENTRY);
    in.prior = actual.store;
    for (change = 0; change < 9; ++change) {
        *cmd = initial;
        switch (change) {
        case 0: strcpy(cmd->tool.path, "/tools/new"); break;
        case 1: cmd->cwd = address("obj/other", 0); break;
        case 2: ++cmd->seconds; break;
        case 3: ++cmd->stdout_cap; break;
        case 4: ++cmd->stderr_cap; break;
        case 5: strcpy(cmd->env[0].name, "MODE"); break;
        case 6: strcpy(cmd->env[0].value, "off"); break;
        case 7:
            cmd->args[1].loc = address("ab", 0);
            cmd->args[2].loc = address("c", 0);
            break;
        case 8: cmd->args[0].kind = ARG_LITERAL; break;
        }
        NEED(build_graph(&g, &issue) == BUILD_OK);
        domain("+0-0", 1, 0, 1, 0);
        NEED(!same(actual.store.entry[0].key, in.prior.entry[0].key));
        NEED(actual.reason[0].kind == CMD_CHANGED);
    }
    *cmd = initial;
    cmd->tool.deterministic = 0;
    NEED(build_graph(&g, &issue) == BUILD_OK);
    domain("+0-0", 1, 0, 1, 0);
    NEED(actual.reason[0].kind == VOLATILE_TOOL);
    NEED(!same(actual.store.entry[0].key, in.prior.entry[0].key));
    in.prior = actual.store;
    domain("+0-0", 1, 0, 1, 0);
    NEED(actual.reason[0].kind == VOLATILE_TOOL);
}

static void discovery_changes(void)
{
    const Location header = address("src/opt.h", 1);
    const Digest empty = content("");
    const ModelEntry *e = &actual.store.entry[0];
    sample(1, 1);
    in.count = 2;
    in.source[0].loc = address("src/main.c", 1);
    in.source[0].digest = content("main");
    in.source[1].loc = header;
    in.source[1].digest = content("first");
    argument(&g.rule[0], ARG_DISCOVER, header);
    argument(&g.rule[0], ARG_READ, in.source[0].loc);
    NEED(build_graph(&g, &issue) == BUILD_OK);
    domain("+0-0", 1, 0, 1, 0);
    in.prior = actual.store;
    ++in.source[1].time;
    domain("+0-0", 0, 0, 0, 1);
    in.source[1].digest = empty;
    domain("+0-0", 1, 0, 1, 0);
    NEED(actual.reason[0].kind == SOURCE_CHANGED);
    NEED(!strcmp(actual.reason[0].name, header.path));
    NEED(same(actual.reason[0].old, content("first")) && same(actual.reason[0].now, empty));
    NEED(e->inputs == 2 && same_location(&e->reads[0].loc, &header));
    NEED(same(e->reads[0].digest, empty) && !e->reads[0].time);
    NEED(same(e->reads[1].digest, in.source[0].digest));
    in.prior = actual.store;
    in.count = 1;
    domain("+0-0", 1, 0, 1, 0);
    NEED(actual.reason[0].kind == SOURCE_CHANGED && same(actual.reason[0].old, empty));
    NEED(!actual.reason[0].now.hex[0] && !same(e->key, in.prior.entry[0].key));
    NEED(e->inputs == 2 && same_location(&e->reads[0].loc, &header));
    NEED(!e->reads[0].digest.hex[0] && same(e->reads[1].digest, in.source[0].digest));
    in.prior = actual.store;
    domain("+0-0", 0, 0, 0, 1);
    in.count = 2;
    domain("+0-0", 1, 0, 1, 0);
    NEED(actual.reason[0].kind == SOURCE_CHANGED && !actual.reason[0].old.hex[0]);
    NEED(same(actual.reason[0].now, empty));
}

static void stop_and_resume(void)
{
    Prediction p;
    diamond(2);
    in.outcome[1].status = INTERRUPTED;
    domain("+0-0+1+2-1-2+3-3", 1, 14, 7, 0);
    NEED(actual.status[1] == INTERRUPTED && actual.status[2] == INTERRUPTED);
    NEED(actual.failed == 6 && actual.blocked == 8 && actual.peak == 2);
    NEED(actual.store.entry[0].present && !actual.store.entry[1].present);
    NEED(!actual.store.entry[2].present && !actual.store.entry[3].present);
    in.prior = actual.store;
    in.outcome[1].status = SUCCESS;
    domain(wide, 6, 8, 14, 1);
    NEED(model_equal(&cold, &actual.store));
    in.count = 0;
    p = forecast();
    NEED(p.blocked == 15 && !(p.will | p.may | p.hit));
    execute(abc, p);
    ++runs;
    NEED(!actual.executed && !actual.hits && actual.blocked == 15);
    NEED(actual.status[0] == MISSING_SOURCE && actual.status[3] == BLOCKED);
    sample(2, 2);
    NEED(build_graph(&g, &issue) == BUILD_OK);
    in.outcome[0].status = TOOL_FAILED;
    domain("+0-0+1-1", 3, 0, 3, 0);
    NEED(actual.failed == 1 && !actual.blocked);
    NEED(!actual.store.entry[0].present && actual.store.entry[1].present);
    in.prior = actual.store;
    in.outcome[0].status = SUCCESS;
    domain("+0+1-1-0", 1, 0, 1, 2);
    NEED(!actual.failed && !actual.blocked);
    diamond(2);
    in.source[in.count] = in.source[0];
    in.source[in.count++].digest = content("conflict");
    NEED(!model_predict(&g, &in, &p));
    NEED(!model_run(&g, &in, wide, &actual));
}

/* Independent oracle. Number every adjacency matrix, including loops.
   Use transitive closure for cycles. Enumerate all linear extensions of
   start and finish events with the required width, without using ranks,
   the implementation's ready queue or the implementation's validator. */
static unsigned parents[4], closure[4], full, roots;
static char word[17];

/* Count pairs (graph, legal word) in another way. At a start choose
   a fresh key and any subset of the finished keys as its producers.
   At a finish choose any active key. This determines the whole graph. */
static unsigned ways(unsigned n, unsigned k, unsigned started, unsigned done)
{
    unsigned sum = 0;
    if (done == n)
        return 1;
    if (started < n && started - done < k)
        sum = (n - started) * BIT(done) * ways(n, k, started+1, done);
    if (started > done)
        sum += (started - done) * ways(n, k, started, done+1);
    return sum;
}

static unsigned cuts;

static void check_events(unsigned n, unsigned k)
{
    BuildRun run;
    unsigned t, active = 0, done = 0, i;
    NEED(build_schedule(&g, word, &run, &issue) == BUILD_OK);
    NEED(!run.busy[0] && run.peak == actual.peak);
    ++cuts;
    for (t = 0; t < 2*n; ++t) {
        unsigned key = word[2*t+1] - '0', seats = 0;
        NEED(key < n);
        if (word[2*t] == '+') {
            NEED(run.start[key] == t && run.done[key] == done);
            NEED(!(parents[key] & ~done) && !((active | done) & BIT(key)));
            active |= BIT(key);
        } else {
            NEED(word[2*t] == '-' && run.finish[key] == t && (active & BIT(key)));
            active &= ~BIT(key);
            done |= BIT(key);
        }
        for (i = 0; i < n; ++i) {
            if (active & BIT(i)) {
                NEED(run.lane[i] < k && !(seats & BIT(run.lane[i])));
                seats |= BIT(run.lane[i]);
            }
        }
        NEED(run.busy[t+1] == seats);
        ++cuts;
    }
    NEED(done == full && !active);
}

static void extensions(unsigned n, unsigned k, unsigned pos, unsigned begun,
                       unsigned done, unsigned active, unsigned peak)
{
    unsigned i;
    if (done == full) {
        word[pos] = 0;
        execute(word, forecast());
        NEED(actual.executed == full && !actual.failed && !actual.blocked);
        NEED(actual.peak == peak);
        NEED(actual.trace.starts == full && actual.trace.finishes == full);
        NEED(model_equal(&actual.store, &saved.store));
        check_events(n, k);
        for (i = 0; i < n; ++i) {
            unsigned j, input = 0;
            const ModelEntry *e = &actual.store.entry[i];
            NEED(actual.trace.seen[i] == parents[i]);
            NEED(actual.store.entry[i].present && actual.store.entry[i].count == 1);
            NEED(same(actual.store.entry[i].outputs[0].digest, in.outcome[i].writes[0].digest));
            for (j = 0; j < n; ++j) {
                if (parents[i] & BIT(j)) {
                    const ModelFile *expected = &in.outcome[j].writes[0];
                    NEED(input < e->inputs);
                    NEED(same_location(&e->reads[input].loc, &expected->loc));
                    NEED(same(e->reads[input].digest, expected->digest));
                    ++input;
                }
            }
            NEED(e->inputs == input);
        }
        ++orders;
        return;
    }
    for (i = 0; i < n; ++i) {
        word[pos + 1] = '0' + i;
        if (!(begun & BIT(i)) && active < k && !(parents[i] & ~done)) {
            word[pos] = '+';
            extensions(n, k, pos + 2, begun | BIT(i), done, active + 1,
                       active + 1 > peak ? active + 1 : peak);
        }
        if ((begun & BIT(i)) && !(done & BIT(i))) {
            word[pos] = '-';
            extensions(n, k, pos + 2, begun, done | BIT(i), active - 1, peak);
        }
    }
}

static void compare_graph(unsigned n, unsigned mask, unsigned k)
{
    BuildPlan plan;
    unsigned i, j, cycle = 0, prior = 0, pos = 0, before = orders;
    BuildFault code;
    ++sweeps;
    full = BIT(n) - 1;
    roots = 0;
    sample(n, k);
    for (i = 0; i < n; ++i) {
        closure[i] = parents[i] = (mask >> (i * n)) & full;
        if (!parents[i])
            roots |= BIT(i);
        for (j = 0; j < n; ++j)
            if (parents[i] & BIT(j))
                reads(i, j);
    }
    for (j = 0; j < n; ++j)
        for (i = 0; i < n; ++i)
            if (closure[i] & BIT(j))
                closure[i] |= closure[j];
    for (i = 0; i < n; ++i)
        cycle |= closure[i] & BIT(i);
    code = build_graph(&g, &issue);
    if (cycle) {
        NEED(code == BUILD_CYCLE && issue.length && issue.length <= n);
        for (i = 0; i < issue.length; ++i) {
            unsigned a = issue.loop[i], b = issue.loop[(i+1) % issue.length];
            NEED(a < n && b < n && (parents[b] & BIT(a)));
        }
        ++cyclic;
        return;
    }
    ++dag;
    NEED(code == BUILD_OK && g.keys == full);
    NEED(build_plan(&g, &plan));
    for (i = 0; i < n; ++i) {
        unsigned rank = 0;
        NEED(g.needs[i] == parents[i] && g.rank[i] < n);
        for (j = 0; j < n; ++j) {
            if (parents[i] & BIT(j)) {
                NEED(g.rank[j] < g.rank[i]);
                if (rank <= g.rank[j])
                    rank = g.rank[j] + 1;
            }
        }
        NEED(g.rank[i] == rank);
    }
    for (i = 0; i < plan.count; ++i) {
        unsigned batch = plan.batch[i], size = 0;
        NEED(batch && !(prior & batch) && !(batch & ~full));
        for (j = 0; j < n; ++j) {
            if (!(batch & BIT(j)))
                continue;
            NEED(!(parents[j] & ~prior));
            word[pos++] = '+';
            word[pos++] = '0' + j;
            ++size;
        }
        NEED(size <= k);
        for (j = 0; j < n; ++j) {
            if (batch & BIT(j)) {
                word[pos++] = '-';
                word[pos++] = '0' + j;
            }
        }
        prior |= batch;
    }
    NEED(prior == full);
    word[pos] = 0;
    {
        Prediction p = forecast();
        NEED(p.will == roots && p.may == (full ^ roots) && !p.hit);
        execute(word, p);
    }
    saved = actual;
    extensions(n, k, 0, 0, 0, 0, 0);
    NEED(orders > before);
}

int main(void)
{
    static const unsigned dags[] = {1, 1, 3, 25, 543};
    unsigned n, mask, k;
    orders_and_cutoff();
    failures_and_aliases();
    NEED(runs == 15 && forecasts == runs);
    checked_targets();
    NEED(runs == 20 && forecasts == runs);
    publication();
    command_changes();
    stop_and_resume();
    NEED(runs == 41 && forecasts == runs);
    discovery_changes();
    NEED(runs == 47 && forecasts == runs);
    printf("s5 domain: ok (%u runs with predictions)\n", runs);
    for (n = 0; n <= 4; ++n) {
        unsigned count[3];
        for (k = 1; k <= 3; ++k) {
            unsigned begin = orders, good = dag, bad = cyclic;
            for (mask = 0; mask < BIT(n * n); ++mask)
                compare_graph(n, mask, k);
            count[k-1] = orders - begin;
            NEED(dag - good == dags[n] && cyclic - bad == BIT(n*n) - dags[n]);
            NEED(count[k-1] == ways(n, k, 0, 0));
        }
        printf("s5 n=%u: %u graphs, %u acyclic, %u/%u/%u schedules at k=1/2/3\n",
               n, BIT(n*n), dags[n], count[0], count[1], count[2]);
    }
    NEED(sweeps == 198201 && dag == 1719 && cyclic == 196482);
    NEED(orders == 32078);
    NEED(forecasts == runs + orders + dag);
    printf("s5 cuts: ok (%u checked worker allocations)\n", cuts);
    printf("s5 graphs: ok (%u comparisons, %u accepted, %u cyclic, "
           "%u plans, %u schedules, %u predictions)\n",
           sweeps, dag, cyclic, dag, orders, forecasts);
    puts("s5 gate: ok");
    return 0;
}
