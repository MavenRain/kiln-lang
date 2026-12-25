/* Public file commands. Only a checked request reaches this boundary. */
#define _POSIX_C_SOURCE 200809L
#include "runtime.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BIT(i) (1u << (i))

static volatile sig_atomic_t interrupted;
/* The proof file is in its place, so a later interrupt does not count. Without a
   proof the exit 130 keeps its priority over 1 and 2. */
static int settled;
static struct sigaction saved;

static void cancel(int sig)
{
    (void)sig;
    interrupted = 1;
}

/* Install before the source read. Keep the handler until the reply
   is flushed and the writer lock has been released. */
int file_begin(Invocation *inv)
{
    struct sigaction handler = {0};
    interrupted = 0;
    settled = 0;
    inv->options.stop = &interrupted;
    handler.sa_handler = cancel;
    sigemptyset(&handler.sa_mask);
    return !sigaction(SIGINT, &handler, &saved);
}

int file_end(int status)
{
    sigaction(SIGINT, &saved, NULL);
    return interrupted && !settled ? 130 : status;
}

/* `named` is the number of operands before LOC: FILE and TARGET give 2
   for langc. A runner has 0, because its plan is fixed. An effect needs
   a FILE, so a runner has no `perform`. */
static int command_arguments(int argc, char **argv, int named, Invocation *inv)
{
    static const char *const op[] = {"dry-run", "build", "explain", "impact", "perform"};
    const int last = named ? PERFORM : IMPACT;
    int i, p = 4, loc;
    if (argc < 4 + named || !*argv[2])
        return 0;
    inv->root = argv[2];
    for (i = 0; i <= last; ++i)
        if (!strcmp(op[i], argv[3]))
            break;
    if (i > last)
        return 0;
    inv->op = i;
    if (named && i == FILE_BUILD && p < argc && !strcmp(argv[p], "--session")) {
        inv->session = 1;
        ++p;
    }
    if ((i == DRY_RUN || i == FILE_BUILD || i == EXPLAIN) && p < argc &&
        !strcmp(argv[p], "--force")) {
        inv->options.force = 1;
        ++p;
    }
    if ((i == DRY_RUN || i == FILE_BUILD) && p < argc && !strcmp(argv[p], "--check-det")) {
        inv->options.repeat = 1;
        ++p;
    }
    if (i == FILE_BUILD && p < argc && !strcmp(argv[p], "--keep-going")) {
        inv->options.keep_going = 1;
        ++p;
    }
    if (i == FILE_BUILD && p < argc && !strcmp(argv[p], "--events")) {
        inv->options.events = 1;
        ++p;
    }
    loc = i == EXPLAIN || i == IMPACT;
    if (argc != p + named + loc)
        return 0;
    if (named) {
        if (!strncmp(argv[p], "--", 2) || !*argv[p] || !*argv[p+1])
            return 0;
        inv->file = argv[p++];
        inv->target = argv[p++];
    }
    inv->location = loc ? argv[p] : NULL;
    return 1;
}

int file_arguments(int argc, char **argv, Invocation *inv)
{
    return command_arguments(argc, argv, 2, inv);
}

static const char *status_name(ActionStatus status)
{
    static const char *const names[] = {
        "Ok", "Blocked", "File", "Tool", "Exit", "Signal", "SpawnFault",
        "Timeout", "Over", "Interrupted", "WRITE_UNDECLARED", "MISSING_OUTPUT",
        "DISCOVERY_OUTSIDE", "NONDETERMINISTIC", "Cache", "InputChanged"
    };
    return names[status];
}

/* All text fields below are checked names, logical locations, closed
   tags or hex. Do not print arbitrary command or host text here. */
static void optional(const char *text)
{
    if (*text)
        printf("\"%s\"", text);
    else
        fputs("null", stdout);
}

static void hex_bytes(const unsigned char *data, unsigned n)
{
    static const char digits[] = "0123456789abcdef";
    unsigned i;
    putchar('"');
    for (i = 0; i < n; ++i) {
        putchar(digits[data[i] >> 4]);
        putchar(digits[data[i] & 15]);
    }
    putchar('"');
}

static void process_result(const ProcResult *r)
{
    switch (r->tag) {
    case PROC_EXIT: printf("{\"Exit\":[%u,", r->detail); break;
    case PROC_SIGNAL: printf("{\"Signal\":[%u,", r->detail); break;
    case PROC_TIMEOUT: fputs("{\"Timeout\":[", stdout); break;
    case PROC_OVER: fputs("{\"Over\":null}", stdout); return;
    case PROC_FAULT: printf("{\"SpawnFault\":\"%s\"}", fs_case(r->detail)); return;
    }
    hex_bytes(r->out.bytes, r->out.count);
    putchar(',');
    hex_bytes(r->err.bytes, r->err.count);
    fputs("]}", stdout);
}

static void observation(BuildTree *tree, const BuildAct *act)
{
    FsReply reply;
    unsigned i;
    if (act->kind == ACT_SPAWN) {
        LiveStep probe = {0};
        probe_tool(tree, &act->rule, &interrupted, &probe);
        process_result(&probe.result);
        return;
    }
    file_effect(tree->root, act, &reply);
    if (reply.code == FS_OVER) {
        fputs("{\"Over\":null}", stdout);
    } else if (reply.code != FS_OK) {
        printf("{\"Error\":\"%s\"}", fs_case(reply.code));
    } else {
        fputs("{\"Value\":", stdout);
        switch (act->kind) {
        case ACT_DIGEST: optional(reply.data.digest.hex); break;
        case ACT_READ: hex_bytes(reply.data.bytes, reply.count); break;
        case ACT_LIST:
            putchar('[');
            for (i = 0; i < reply.count; ++i) {
                const char *name = reply.data.names[i];
                if (i)
                    putchar(',');
                hex_bytes((const unsigned char *)name, strlen(name));
            }
            putchar(']');
            break;
        case ACT_WRITE: case ACT_REMOVE: case ACT_SPAWN: fputs("null", stdout); break;
        }
        putchar('}');
    }
}

static void slots(const PlanRequest *p)
{
    unsigned i;
    fputs(",\"slots\":[", stdout);
    for (i = 0; i < p->graph.count; ++i)
        printf("%s[\"%s\",%u]", i ? "," : "", p->name[i], p->graph.key[i]);
    putchar(']');
}

static void indices(unsigned mask)
{
    unsigned i, n = 0;
    putchar('[');
    for (i = 0; i < BUILD_SLOTS; ++i)
        if (mask & BIT(i))
            printf("%s%u", n++ ? "," : "", i);
    putchar(']');
}

static void print_fault(const LiveStep *s)
{
    printf("\"%s\",", status_name(s->status));
    optional(s->error == FS_OK ? "" : fs_case(s->error));
}

static void forecast(const PlanRequest *p, const LiveRun *run)
{
    unsigned i, n = 0;
    const Prediction *q = &run->prediction;
    printf("{\"schema\":\"kiln-dry-v1\",\"target\":\"%s\"", p->target);
    slots(p);
    fputs(",\"hit\":", stdout);
    indices(q->hit);
    fputs(",\"will-run\":", stdout);
    indices(q->will);
    fputs(",\"may-run\":", stdout);
    indices(q->may);
    fputs(",\"blocked\":", stdout);
    indices(q->blocked);
    fputs(",\"faults\":[", stdout);
    for (i = 0; i < p->graph.count; ++i)
        if (q->blocked & BIT(i)) {
            printf("%s[%u,", n++ ? "," : "", i);
            print_fault(&run->step[i]);
            putchar(']');
        }
    puts("]}");
}

static void decision(const PlanRequest *p, const LiveStep *s, unsigned i)
{
    static const char *const reasons[] = {
        "Hit", "Pending", "Blocked", "NoEntry", "ToolChanged", "CmdChanged",
        "EnvChanged", "SourceChanged", "DiscoveredChanged", "UpstreamChanged", "Forced"
    };
    const Explanation *e = &s->reason;
    switch (e->kind) {
    case WHY_HIT:
        printf("{\"Hit\":\"%s\"}", s->row.key.hex);
        return;
    case WHY_BLOCKED:
        fputs("{\"Blocked\":[", stdout);
        print_fault(s);
        fputs("]}", stdout);
        return;
    case WHY_PENDING:
        fputs("{\"Pending\":", stdout);
        indices(p->graph.needs[i]);
        putchar('}');
        return;
    default:
        printf("{\"Miss\":{\"reason\":\"%s\"", reasons[e->kind]);
        if (*e->name)
            printf(",\"name\":\"%s\"", e->name);
        if (e->kind == WHY_UPSTREAM)
            printf(",\"rule\":\"%s\"", p->name[e->owner]);
        if (*e->old.hex || *e->now.hex) {
            fputs(",\"old\":", stdout);
            optional(e->old.hex);
            fputs(",\"new\":", stdout);
            optional(e->now.hex);
        }
        fputs("}}", stdout);
    }
}

static void reason_tree(const PlanRequest *p, const LiveRun *run, unsigned i)
{
    unsigned j, n = 0;
    printf("{\"slot\":%u,\"rule\":\"%s\",\"decision\":", i, p->name[i]);
    decision(p, &run->step[i], i);
    fputs(",\"parents\":[", stdout);
    for (j = 0; j < p->graph.count; ++j)
        if (p->graph.needs[i] & BIT(j)) {
            if (n++)
                putchar(',');
            reason_tree(p, run, j);
        }
    fputs("]}", stdout);
}

static void observations(const LiveRun *run)
{
    static const char *const kind[] = {
        "begin", "own", "start", "exit", "ok", "fail", "block"
    };
    unsigned i;
    printf(",\"peak\":%u,\"child_peak\":%u,\"visits\":\"%s\",\"events\":[",
           run->peak, run->child_peak, run->visits);
    for (i = 0; i < run->count; ++i) {
        const RunEvent *e = &run->events[i];
        printf("%s[\"%s\",%u,", i ? "," : "", kind[e->kind], e->key);
        if (e->lane == BUILD_SLOTS)
            fputs("null", stdout);
        else
            printf("%u", e->lane);
        printf(",%u,%u,%u]", e->attempt, e->busy, e->children);
    }
    putchar(']');
}

static void build_result(const PlanRequest *p, const LiveRun *run, int events)
{
    unsigned i, n = 0;
    printf("{\"schema\":\"kiln-build-v1\",\"target\":\"%s\"", p->target);
    slots(p);
    printf(",\"status\":\"%s\",\"starts\":%u,\"executed\":",
           status_name(run->status), run->starts);
    indices(run->executed);
    fputs(",\"hit\":", stdout);
    indices(run->hits);
    fputs(",\"steps\":[", stdout);
    for (i = 0; i < p->graph.count; ++i) {
        const LiveStep *s = &run->step[i];
        const ActionRecord *r = live_outputs(&p->graph, run, i);
        if (!(p->graph.keys & BIT(i)))
            continue;
        printf("%s{\"slot\":%u,\"status\":\"%s\",\"starts\":%u,\"decision\":",
               n++ ? "," : "", i, status_name(s->status), s->starts);
        decision(p, s, i);
        if (s->error != FS_OK)
            printf(",\"error\":\"%s\"", fs_case(s->error));
        if (r) {
            unsigned j;
            printf(",\"key\":\"%s\",\"outputs\":[", r->key.hex);
            for (j = 0; j < r->count; ++j)
                printf("%s[\"output/%s\",\"%s\"]", j ? "," : "",
                       r->outputs[j].loc.path, r->outputs[j].digest.hex);
            putchar(']');
        }
        fputs(",\"process\":", stdout);
        if (s->starts || s->status == RUN_SPAWN)
            process_result(&s->result);
        else
            fputs("null", stdout);
        putchar('}');
    }
    putchar(']');
    if (events)
        observations(run);
    puts("}");
}

static int select_location(const BuildGraph *g, const char *name, int inputs,
                           Location *selected)
{
    unsigned i, j;
    char path[FS_PATH];
    for (i = 0; i < g->count; ++i) {
        const BuildRule *r = &g->rule[i];
        for (j = 0; j < r->count; ++j) {
            if (fs_location(&r->outputs[j], path) == FS_OK && !strcmp(name, path)) {
                *selected = r->outputs[j];
                return 1;
            }
        }
        if (!inputs)
            continue;
        for (j = 0; j < r->cmd.argc; ++j) {
            const BuildArg *a = &r->cmd.args[j];
            if (build_read(a->kind) &&
                fs_location(&a->loc, path) == FS_OK && !strcmp(name, path)) {
                *selected = a->loc;
                return 1;
            }
        }
    }
    return 0;
}

#ifndef KILN_NATIVE
/* The build reply does not change. One session line follows it. If the session
   cannot begin, no action starts and there is no build reply. */
static int build_session(BuildTree *tree, const PlanRequest *p, Invocation *inv,
                         LiveRun *run)
{
    FsCode recovery;
    SessionWork *w = session_begin(tree, &inv->options, &recovery);
    sigset_t old;
    int status;
    if (!w)
        return 1;
    execute_recovered(tree, &p->graph, &inv->options, run, recovery);
    reply_begin(&old);
    build_result(p, run, inv->options.events);
    reply_end(&old);
    status = session_end(w, tree, &p->graph, &inv->options, run, status_name(run->status));
    settled = !status;
    return status;
}
#endif

static int operate(BuildTree *tree, const PlanRequest *p, Invocation *inv,
                   const Location *loc)
{
    LiveRun *run;
    int status = 0;
    if (inv->op == PERFORM) {
        printf("{\"schema\":\"kiln-act-v1\",\"name\":\"%s\",\"result\":", p->target);
        observation(tree, p->effect);
        puts("}");
        return 0;
    }
    run = calloc(1, sizeof(*run));
    if (!run) {
        puts("{\"schema\":\"kiln-host-v1\",\"error\":\"Io\"}");
        return 1;
    }
#ifndef KILN_NATIVE
    if (inv->op == FILE_BUILD && inv->session) {
        status = build_session(tree, p, inv, run);
        free(run);
        return status;
    }
#endif
    if (inv->op == FILE_BUILD) {
        execute_files(tree, &p->graph, &inv->options, run);
        build_result(p, run, inv->options.events);
        status = run->status != RUN_OK;
    } else {
        predict_files(tree, &p->graph, &inv->options, run);
        if (inv->op == DRY_RUN) {
            forecast(p, run);
        } else {
            int owner = build_owner(&p->graph, loc, NULL);
            printf("{\"schema\":\"kiln-explain-v1\",\"target\":\"%s\","
                   "\"location\":\"%s\",\"tree\":", p->target, inv->location);
            reason_tree(p, run, owner);
            puts("}");
        }
    }
    free(run);
    return status;
}

/* Read plan data only, so that a runner gives the same replies. An
   unknown location gives -1 before a tree is opened. */
int plan_command(const PlanRequest *p, Invocation *inv)
{
    Location loc = {0};
    BuildTree tree;
    TreeMode mode = TREE_QUERY;
    FsCode code;
    int status;
    if (inv->location &&
        !select_location(&p->graph, inv->location, inv->op == IMPACT, &loc))
        return -1;
    if (inv->op == IMPACT) {
        printf("{\"schema\":\"kiln-impact-v1\",\"target\":\"%s\","
               "\"location\":\"%s\"", p->target, inv->location);
        slots(p);
        fputs(",\"reachable\":", stdout);
        indices(impact_files(&p->graph, &loc));
        puts("}");
        return 0;
    }
    if (inv->op == FILE_BUILD)
        mode = TREE_BUILD;
    if (inv->op == PERFORM)
        mode = p->effect->kind == ACT_SPAWN ? TREE_BUILD : TREE_EFFECT;
    if (interrupted) {
        if (inv->op != FILE_BUILD)
            return 130;
        tree.root = tree.state = -1;
        return operate(&tree, p, inv, &loc);
    }
    code = tree_open(&tree, inv->root, mode);
    if (code == FS_OK && inv->op == PERFORM && tree.state >= 0)
        code = cache_recover(&tree);
    if (code != FS_OK) {
        tree_close(&tree);
        printf("{\"schema\":\"kiln-host-v1\",\"error\":\"%s\"}\n", fs_case(code));
        return 1;
    }
    status = operate(&tree, p, inv, &loc);
    tree_close(&tree);
    return status;
}

#ifndef KILN_NATIVE
int file_command(File *file, Invocation *inv)
{
    const PlanRequest *p = file->plan;
    int status;
    if (inv->op == MEMORY) {
        size_t bytes;
        const BuildGraph *g = &p->graph;
        if (!runner_bound(g, &bytes))
            return refuse(file, (Position){0, 0}, "CAP_EXCEEDED", "invalid worker bound",
                          "use at least one worker within the bound");
        printf("{\"schema\":\"kiln-memory-v1\",\"target\":\"%s\",\"slots\":%u,"
               "\"worker_cap\":%u,\"workers\":%u,\"fixed\":%u,\"stack\":%u,"
               "\"per_worker\":%u,\"bytes\":%lu}\n", p->target, g->capacity,
               g->worker_cap, g->workers, RUN_FIXED, RUN_STACK, RUN_WORKER,
               (unsigned long)bytes);
        return 0;
    }
    status = plan_command(p, inv);
    if (status < 0)
        return refuse(file, (Position){0, 0}, "PLAN_LOC", "unknown location",
                      "give a location of the selected graph");
    return status;
}
#else
/* The plan table of a runner. After the first fault each read gives zero
   and `ok` stays 0, so one test at the end is enough. */
typedef struct {
    const unsigned char *at;
    size_t left;
    int ok;
} TableReader;

static unsigned table_word(TableReader *t)
{
    unsigned value;
    if (!t->ok || t->left < 4) {
        t->ok = 0;
        return 0;
    }
    value = (unsigned)t->at[0] | (unsigned)t->at[1] << 8 |
            (unsigned)t->at[2] << 16 | (unsigned)t->at[3] << 24;
    t->at += 4;
    t->left -= 4;
    return value;
}

static unsigned table_upto(TableReader *t, unsigned cap)
{
    unsigned value = table_word(t);
    if (value > cap) {
        t->ok = 0;
        return 0;
    }
    return value;
}

/* `text` has cap + 1 bytes. */
static void table_text(TableReader *t, char *text, unsigned cap)
{
    unsigned n = table_upto(t, cap);
    if (!t->ok || n > t->left || (n && memchr(t->at, 0, n))) {
        t->ok = 0;
        return;
    }
    memcpy(text, t->at, n);
    text[n] = 0;
    t->at += n;
    t->left -= n;
}

static void table_place(TableReader *t, Location *loc)
{
    table_text(t, loc->path, BUILD_PATH);
    loc->source = (int)table_upto(t, 1);
}

static void table_rule(TableReader *t, BuildRule *r)
{
    BuildCmd *c = &r->cmd;
    unsigned i;
    table_text(t, c->tool.path, BUILD_TEXT + 1);
    table_text(t, c->tool.digest.hex, HASH_LEN);
    c->tool.deterministic = (int)table_upto(t, 1);
    table_place(t, &c->cwd);
    c->seconds = table_word(t);
    c->stdout_cap = table_word(t);
    c->stderr_cap = table_word(t);
    c->envc = table_upto(t, BUILD_ENV);
    for (i = 0; i < c->envc; ++i) {
        table_text(t, c->env[i].name, BUILD_NAME);
        table_text(t, c->env[i].value, BUILD_TEXT);
    }
    c->argc = table_upto(t, BUILD_ARGS);
    for (i = 0; i < c->argc; ++i) {
        c->args[i].kind = (ArgKind)table_upto(t, ARG_PACK);
        table_place(t, &c->args[i].loc);
    }
    r->count = table_upto(t, BUILD_OUTPUTS);
    for (i = 0; i < r->count; ++i)
        table_place(t, &r->outputs[i]);
}

/* The caller clears `p` and gives MAX_NAME + 1 bytes for the target. The
   table holds no derived field: build_graph makes them again. */
static int plan_decode(const unsigned char *table, size_t size, PlanRequest *p,
                       char *target)
{
    TableReader t = {0};
    BuildGraph *g = &p->graph;
    BuildIssue issue;
    unsigned i;
    if (size < 8 || memcmp(table, "KILNPLAN", 8))
        return 0;
    t.at = table + 8;
    t.left = size - 8;
    t.ok = 1;
    if (table_word(&t) != 1)
        return 0;
    table_text(&t, target, MAX_NAME);
    g->count = table_upto(&t, BUILD_SLOTS);
    g->capacity = table_word(&t);
    g->workers = table_word(&t);
    g->worker_cap = table_word(&t);
    for (i = 0; i < g->count; ++i) {
        table_text(&t, p->name[i], MAX_NAME);
        table_rule(&t, &g->rule[i]);
    }
    if (!t.ok || t.left)
        return 0;
    p->target = target;
    return build_graph(g, &issue) == BUILD_OK;
}

int native_main(int argc, char **argv, const unsigned char *table, size_t size)
{
    Invocation inv = {0};
    PlanRequest plan;
    char target[MAX_NAME + 1];
    int status;
    if (argc < 2 || strcmp(argv[1], "--root") ||
        !command_arguments(argc, argv, 0, &inv)) {
        fputs("usage: runner --root DIR dry-run|build|explain|impact [OPTIONS] [LOC]\n",
              stderr);
        return 2;
    }
    if (!file_begin(&inv)) {
        puts("{\"schema\":\"kiln-host-v1\",\"error\":\"Io\"}");
        return 1;
    }
    memset(&plan, 0, sizeof(plan));
    if (!plan_decode(table, size, &plan, target)) {
        puts("{\"schema\":\"kiln-native-v1\",\"error\":\"PLAN_TABLE\"}");
        status = 1;
    } else {
        status = plan_command(&plan, &inv);
        if (status < 0) {
            puts("{\"schema\":\"kiln-native-v1\",\"error\":\"PLAN_LOC\"}");
            fputs("langc: PLAN_LOC: 0:0: unknown location; "
                  "give a location of the selected graph\n", stderr);
            status = 1;
        }
    }
    if (fflush(stdout) || ferror(stdout)) {
        fputs("langc: IO: cannot write the result\n", stderr);
        status = 2;
    }
    return file_end(status);
}
#endif
