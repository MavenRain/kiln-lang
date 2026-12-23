/* The entry of a native runner. The build passes a folder with
   core-text.c, the output of `textgen --c` for the nine core units. This
   file includes that text, so it can call the static parser and the
   static decoder. The macros are the union of docs/NATIVE.md, section 5.
   Usage: runner WORK. WORK is an existing folder for one new tree. */
#define _GNU_SOURCE
#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#define KILN_NATIVE 1
#include "core-text.c"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "table.h"

#define T_NO "/nonexistent/kiln-s10"

typedef struct {
    int status;
    size_t outn, errn;
    char out[8192], err[2048];
} TReply;

static unsigned t_checks, t_failed;

static const char t_usage[] =
    "usage: runner --root DIR dry-run|build|explain|impact [OPTIONS] [LOC]\n";
static const char t_loc[] = "{\"schema\":\"kiln-native-v1\",\"error\":\"PLAN_LOC\"}\n";
static const char t_loc_err[] =
    "langc: PLAN_LOC: 0:0: unknown location; "
    "give a location of the selected graph\n";
static const char t_bad_table[] =
    "{\"schema\":\"kiln-native-v1\",\"error\":\"PLAN_TABLE\"}\n";

static void t_check(int ok, const char *name)
{
    ++t_checks;
    if (!ok) {
        ++t_failed;
        printf("FAIL %s\n", name);
    }
}

/* Plans, built directly. */

static void t_place(Location *loc, const char *path, int source)
{
    strcpy(loc->path, path);
    loc->source = source;
}

static BuildRule *t_slot(PlanRequest *p, const char *name)
{
    strcpy(p->name[p->graph.count], name);
    return &p->graph.rule[p->graph.count++];
}

static void t_tool(BuildRule *r, const char *path, char digit, int deterministic)
{
    strcpy(r->cmd.tool.path, path);
    memset(r->cmd.tool.digest.hex, digit, HASH_LEN);
    r->cmd.tool.deterministic = deterministic;
}

static void t_limits(BuildRule *r, unsigned seconds, unsigned out, unsigned err)
{
    r->cmd.seconds = seconds;
    r->cmd.stdout_cap = out;
    r->cmd.stderr_cap = err;
}

static void t_env(BuildRule *r, const char *name, const char *value)
{
    BuildBinding *b = &r->cmd.env[r->cmd.envc++];
    strcpy(b->name, name);
    strcpy(b->value, value);
}

static void t_arg(BuildRule *r, ArgKind kind, const char *path, int source)
{
    BuildArg *a = &r->cmd.args[r->cmd.argc++];
    a->kind = kind;
    t_place(&a->loc, path, source);
}

static void t_out(BuildRule *r, const char *path)
{
    t_arg(r, ARG_WRITE, path, 0);
    t_place(&r->outputs[r->count++], path, 0);
}

static void t_start(PlanRequest *p, const char *target, unsigned capacity,
                    unsigned workers, unsigned worker_cap)
{
    memset(p, 0, sizeof(*p));
    p->target = target;
    p->graph.capacity = capacity;
    p->graph.workers = workers;
    p->graph.worker_cap = worker_cap;
}

/* A path has a root name and a rest, or fs_location refuses it. */
static void t_one(PlanRequest *p)
{
    BuildRule *r;
    t_start(p, "app", 3, 2, 4);
    r = t_slot(p, "main");
    t_tool(r, "/bin/cp", 'a', 1);
    t_place(&r->cmd.cwd, "w/d", 0);
    t_limits(r, 5, 300, 65536);
    t_env(r, "LANG", "C");
    t_arg(r, ARG_LITERAL, "-p", 0);
    t_arg(r, ARG_READ, "s/a.c", 1);
    t_out(r, "o/app.o");
}

static void t_left(BuildRule *r)
{
    t_tool(r, "/bin/cc2", 'b', 0);
    t_place(&r->cmd.cwd, "w/l", 1);
    t_limits(r, 2, 102, 202);
    t_arg(r, ARG_LITERAL, "-l", 0);
    t_arg(r, ARG_READ, "o/base.o", 0);
    t_out(r, "o/left.o");
}

/* A diamond and one more name for its left side. */
static void t_many(PlanRequest *p)
{
    BuildRule *r;
    t_start(p, "all", 6, 2, 3);
    r = t_slot(p, "base");
    t_tool(r, "/bin/cc1", 'a', 1);
    t_place(&r->cmd.cwd, "w/b", 0);
    t_limits(r, 1, 101, 201);
    t_env(r, "A", "1");
    t_env(r, "B", "");
    t_arg(r, ARG_READ, "s/a.c", 1);
    t_out(r, "o/base.o");
    t_out(r, "o/base.d");
    t_left(t_slot(p, "left"));
    r = t_slot(p, "right");
    t_tool(r, "/bin/cc3", 'c', 1);
    t_place(&r->cmd.cwd, "w/r", 0);
    t_limits(r, 3, 103, 203);
    t_arg(r, ARG_DISCOVER, "s/h", 1);
    t_arg(r, ARG_READ, "o/base.d", 0);
    t_out(r, "o/right.o");
    r = t_slot(p, "top");
    t_tool(r, "/bin/cc4", 'd', 0);
    t_place(&r->cmd.cwd, "w/t", 1);
    t_limits(r, 4, 104, 204);
    t_arg(r, ARG_PACK, "s/src", 1);
    t_arg(r, ARG_READ, "o/left.o", 0);
    t_arg(r, ARG_READ, "o/right.o", 0);
    t_out(r, "o/top");
    t_left(t_slot(p, "again"));
}

/* Every count and every text at its cap. */
static void t_full(PlanRequest *p)
{
    static char target[MAX_NAME + 1];
    unsigned i, j;
    memset(target, 't', MAX_NAME);
    t_start(p, target, BUILD_SLOTS, BUILD_SLOTS, BUILD_SLOTS);
    p->graph.count = BUILD_SLOTS;
    for (i = 0; i < BUILD_SLOTS; ++i) {
        BuildRule *r = &p->graph.rule[i];
        memset(p->name[i], 'n', MAX_NAME);
        memset(r->cmd.tool.path, 'p', BUILD_TEXT + 1);
        memset(r->cmd.tool.digest.hex, 'e', HASH_LEN);
        memset(r->cmd.cwd.path, 'w', BUILD_PATH);
        t_limits(r, 0xffffffffu, 0xfffffffeu, 0x80000000u);
        r->cmd.envc = BUILD_ENV;
        for (j = 0; j < BUILD_ENV; ++j) {
            memset(r->cmd.env[j].name, 'E', BUILD_NAME);
            memset(r->cmd.env[j].value, 'v', BUILD_TEXT);
        }
        r->cmd.argc = BUILD_ARGS;
        for (j = 0; j < BUILD_ARGS; ++j)
            memset(r->cmd.args[j].loc.path, 'l', BUILD_PATH);
        r->count = BUILD_OUTPUTS;
        for (j = 0; j < BUILD_OUTPUTS; ++j) {
            memset(r->outputs[j].path, 'o', BUILD_PATH);
            r->outputs[j].path[0] = (char)('a' + i);
            r->outputs[j].path[1] = (char)('a' + j);
        }
    }
}

/* Name the first field that differs. NULL means equal. */

static int t_place_differs(const Location *a, const Location *b)
{
    return strcmp(a->path, b->path) || a->source != b->source;
}

static const char *t_rule_lost(const BuildRule *a, const BuildRule *b)
{
    const BuildCmd *x = &a->cmd, *y = &b->cmd;
    unsigned i;
    if (strcmp(x->tool.path, y->tool.path))
        return "tool path";
    if (strcmp(x->tool.digest.hex, y->tool.digest.hex))
        return "tool digest";
    if (x->tool.deterministic != y->tool.deterministic)
        return "deterministic";
    if (t_place_differs(&x->cwd, &y->cwd))
        return "cwd";
    if (x->seconds != y->seconds)
        return "seconds";
    if (x->stdout_cap != y->stdout_cap)
        return "stdout_cap";
    if (x->stderr_cap != y->stderr_cap)
        return "stderr_cap";
    if (x->envc != y->envc)
        return "envc";
    if (x->argc != y->argc)
        return "argc";
    if (a->count != b->count)
        return "output count";
    for (i = 0; i < x->envc; ++i)
        if (strcmp(x->env[i].name, y->env[i].name) ||
            strcmp(x->env[i].value, y->env[i].value))
            return "env";
    for (i = 0; i < x->argc; ++i)
        if (x->args[i].kind != y->args[i].kind ||
            t_place_differs(&x->args[i].loc, &y->args[i].loc))
            return "args";
    for (i = 0; i < a->count; ++i)
        if (t_place_differs(&a->outputs[i], &b->outputs[i]))
            return "outputs";
    return NULL;
}

static const char *t_lost(const PlanRequest *a, const PlanRequest *b)
{
    const BuildGraph *x = &a->graph, *y = &b->graph;
    unsigned i;
    if (strcmp(a->target, b->target))
        return "target";
    if (x->count != y->count)
        return "count";
    if (x->capacity != y->capacity)
        return "capacity";
    if (x->workers != y->workers)
        return "workers";
    if (x->worker_cap != y->worker_cap)
        return "worker_cap";
    if (x->keys != y->keys)
        return "keys";
    for (i = 0; i < x->count; ++i) {
        const char *lost = t_rule_lost(&x->rule[i], &y->rule[i]);
        if (lost)
            return lost;
        if (strcmp(a->name[i], b->name[i]))
            return "name";
        if (x->key[i] != y->key[i])
            return "key";
        if (x->needs[i] != y->needs[i])
            return "needs";
        if (x->rank[i] != y->rank[i])
            return "rank";
    }
    return NULL;
}

/* The copy has the exact size, so a memory checker sees a long read. */
static int t_decode(const unsigned char *data, size_t n, PlanRequest *p)
{
    static char target[MAX_NAME + 1];
    unsigned char *copy = malloc(n ? n : 1);
    int ok;
    if (!copy)
        return -1;
    memcpy(copy, data, n);
    memset(p, 0, sizeof(*p));
    memset(target, 0, sizeof(target));
    ok = plan_decode(copy, n, p, target);
    free(copy);
    return ok;
}

/* The full table of the one-rule plan, calculated by hand: 239 bytes. */
static const char t_hand[] =
    "KILNPLAN" "\1\0\0\0"
    "\3\0\0\0" "app"
    "\1\0\0\0" "\3\0\0\0" "\2\0\0\0" "\4\0\0\0"
    "\4\0\0\0" "main"
    "\7\0\0\0" "/bin/cp"
    "\100\0\0\0"
    "aaaaaaaaaaaaaaaa" "aaaaaaaaaaaaaaaa" "aaaaaaaaaaaaaaaa" "aaaaaaaaaaaaaaaa"
    "\1\0\0\0"
    "\3\0\0\0" "w/d" "\0\0\0\0"
    "\5\0\0\0" "\54\1\0\0" "\0\0\1\0"
    "\1\0\0\0" "\4\0\0\0" "LANG" "\1\0\0\0" "C"
    "\3\0\0\0"
    "\0\0\0\0" "\2\0\0\0" "-p" "\0\0\0\0"
    "\1\0\0\0" "\5\0\0\0" "s/a.c" "\1\0\0\0"
    "\2\0\0\0" "\7\0\0\0" "o/app.o" "\0\0\0\0"
    "\1\0\0\0" "\7\0\0\0" "o/app.o" "\0\0\0\0";

static PlanRequest t_p1, t_p5, t_p8, t_got;
static PlanTable t_w1, t_w5, t_w8;
static unsigned char t_grown[sizeof(t_w8.bytes) + 4096];

/* Add one element of n bytes at `at` and add one to the count at `word`. */
static size_t t_grow(const PlanTable *t, size_t word, size_t at,
                     const unsigned char *add, size_t n)
{
    unsigned value;
    memcpy(t_grown, t->bytes, at);
    memcpy(t_grown + at, add, n);
    memcpy(t_grown + at + n, t->bytes + at, t->count - at);
    value = t_grown[word] + 256u * t_grown[word + 1] + 1;
    t_grown[word] = (unsigned char)(value % 256);
    t_grown[word + 1] = (unsigned char)(value / 256);
    return t->count + n;
}

static void t_patch(size_t at, unsigned char value, const char *name)
{
    memcpy(t_grown, t_w1.bytes, t_w1.count);
    t_grown[at] = value;
    t_check(t_decode(t_grown, t_w1.count, &t_got) == 0, name);
}

static void t_equal(PlanRequest *p, const PlanTable *t, const char *name)
{
    BuildIssue issue;
    const char *lost;
    t_check(build_graph(&p->graph, &issue) == BUILD_OK, name);
    t_check(t_decode(t->bytes, t->count, &t_got) == 1, name);
    lost = t_got.target ? t_lost(p, &t_got) : "target pointer";
    t_check(!lost, lost ? lost : name);
}

/* The texts of one full rule, in the order of the table: name, tool path,
   digest, cwd, then the env pairs, the arguments and the outputs. */
enum {
    T_ENV = 4,
    T_ARGS = T_ENV + 2 * BUILD_ENV,
    T_OUTPUTS = T_ARGS + BUILD_ARGS,
    T_TEXTS = T_OUTPUTS + BUILD_OUTPUTS
};

/* Text number i of a full plan. Text 0 is the target. A refused plan does
   not show it, so it is empty here. */
static const char *t_text(const PlanRequest *p, unsigned i)
{
    unsigned slot = i ? (i - 1) / T_TEXTS : 0, at = i ? (i - 1) % T_TEXTS : 0;
    const BuildRule *r = &p->graph.rule[slot];
    const char *const head[T_ENV] = {p->name[slot], r->cmd.tool.path,
                                     r->cmd.tool.digest.hex, r->cmd.cwd.path};
    const BuildBinding *b;
    if (!i)
        return "";
    if (at >= T_OUTPUTS)
        return r->outputs[at - T_OUTPUTS].path;
    if (at >= T_ARGS)
        return r->cmd.args[at - T_ARGS].loc.path;
    if (at < T_ENV)
        return head[at];
    b = &r->cmd.env[(at - T_ENV) / 2];
    return (at - T_ENV) % 2 ? b->value : b->name;
}

/* Count number i of a full plan: three for each rule, then the slots. */
static unsigned t_count(const PlanRequest *p, unsigned i)
{
    const BuildRule *r = &p->graph.rule[i / 3 % BUILD_SLOTS];
    if (i / 3 >= BUILD_SLOTS)
        return p->graph.count;
    return i % 3 == 0 ? r->cmd.envc : i % 3 == 1 ? r->cmd.argc : r->count;
}

/* The decoder stops at a field over its cap. This field must be empty. The
   field that the decoder reads before it must be full: this shows that the
   number i gives the correct field. */
static int t_stops(const char *kind, unsigned i, int empty, int before)
{
    if (!empty)
        printf("%s %u over its cap is not empty\n", kind, i);
    if (!before)
        printf("%s %u: the field before it is empty\n", kind, i);
    return empty && before;
}

static void t_tables(void)
{
    static const unsigned key[] = {0, 1, 2, 3, 1}, needs[] = {0, 1, 1, 6, 0},
                          rank[] = {0, 1, 1, 2, 1};
    static const unsigned char head[] = {5, 0, 0, 0, 6, 0, 0, 0, 2, 0, 0, 0,
                                         3, 0, 0, 0, 4, 0, 0, 0, 'b', 'a', 's', 'e'};
    static const unsigned char tail[] = {1, 0, 0, 0, 8, 0, 0, 0, 'o', '/', 'l', 'e',
                                         'f', 't', '.', 'o', 0, 0, 0, 0};
    unsigned i, same = 0, passed = 0, stops;
    size_t n;
    t_one(&t_p1);
    t_many(&t_p5);
    t_full(&t_p8);
    want_plan(&t_w1, &t_p1);
    want_plan(&t_w5, &t_p5);
    want_plan(&t_w8, &t_p8);

    t_check(sizeof(t_hand) - 1 == 239,"hand table size");
    t_check(t_w1.count == sizeof(t_hand) - 1 &&
            !memcmp(t_w1.bytes, t_hand, sizeof(t_hand) - 1), "hand table bytes");
    t_check(!memcmp(t_w5.bytes + 19, head, sizeof(head)), "diamond head");
    t_check(!memcmp(t_w5.bytes + t_w5.count - sizeof(tail), tail, sizeof(tail)),
            "diamond tail");
    t_check(t_w8.texts == 353 && t_w8.lists == 25, "full marks");

    t_equal(&t_p1, &t_w1, "one rule");
    t_equal(&t_p5, &t_w5, "diamond");
    t_check(t_got.graph.keys == 15 && !memcmp(t_got.graph.key, key, sizeof(key)) &&
            !memcmp(t_got.graph.needs, needs, sizeof(needs)) &&
            !memcmp(t_got.graph.rank, rank, sizeof(rank)), "diamond derived");
    t_equal(&t_p8, &t_w8, "full");

    /* A field that the decoder or the comparison loses gives an equal
       plan after a change of its bytes. */
    for (n = 0; n < t_w5.count; ++n) {
        memcpy(t_grown, t_w5.bytes, t_w5.count);
        t_grown[n] ^= 1;
        if (t_decode(t_grown, t_w5.count, &t_got) == 1 && !t_lost(&t_p5, &t_got)) {
            printf("byte %lu is not read\n", (unsigned long)n);
            ++same;
        }
    }
    t_check(!same, "each byte has an effect");

    for (n = 0; n < t_w5.count; ++n)
        passed += t_decode(t_w5.bytes, n, &t_got) != 0;
    t_check(!passed, "each short table");
    memcpy(t_grown, t_w5.bytes, t_w5.count);
    t_grown[t_w5.count] = 0;
    t_check(t_decode(t_grown, t_w5.count + 1, &t_got) == 0, "one extra byte");

    for (passed = 0, stops = 0, i = 0; i < t_w8.texts; ++i) {
        size_t at = t_w8.text[i];
        size_t length = t_w8.bytes[at] + 256u * t_w8.bytes[at + 1];
        n = t_grow(&t_w8, at, at + 4 + length, (const unsigned char *)"x", 1);
        passed += t_decode(t_grown, n, &t_got) != 0;
        stops += t_stops("text", i, !t_text(&t_got, i)[0],
                         i < 2 || t_text(&t_got, i - 1)[0]);
    }
    t_check(!passed, "each text over its cap");
    t_check(stops == t_w8.texts, "the decoder stops at each text over its cap");

    /* build_graph also refuses a plan with a count over its cap, so the reply 0
       does not show that the decoder refused it. The table has the count of the
       slots first, and want_plan notes it last. */
    for (passed = 0, stops = 0, i = 0; i < t_w8.lists; ++i) {
        const WantList *list = &t_w8.list[i];
        unsigned last = t_w8.lists - 1;
        n = t_grow(&t_w8, list->word, list->end, t_w8.bytes + list->item,
                   list->end - list->item);
        passed += t_decode(t_grown, n, &t_got) != 0;
        stops += t_stops("count", i, !t_count(&t_got, i),
                         i == last || t_count(&t_got, i ? i - 1 : last));
    }
    t_check(!passed, "each count over its cap");
    t_check(stops == t_w8.lists, "the decoder stops at each count over its cap");

    t_patch(0, 'k', "magic");
    t_patch(8, 2, "version");
    t_patch(11, 1, "version, high byte");
    t_patch(16, 0, "NUL in a text");
    t_patch(27, 0, "no workers");
    t_patch(122, 2, "deterministic flag");
    t_patch(133, 2, "source flag");
    t_patch(170, 5, "argument kind");
}

/* Commands, each in a child. */

static size_t t_drain(int fd, char *data, size_t cap)
{
    size_t n = 0;
    ssize_t got = 1;
    while (n < cap && got > 0) {
        got = read(fd, data + n, cap - n);
        if (got > 0)
            n += (size_t)got;
    }
    close(fd);
    return n;
}

static void t_run(const char *const *args, const unsigned char *table, size_t size,
                  int broken, TReply *r)
{
    char *argv[10] = {0};
    int out[2], err[2], argc, status = 0;
    pid_t pid;
    memset(r, 0, sizeof(*r));
    r->status = -1;
    argv[0] = "/some/where/NAME";
    for (argc = 1; argc < 9 && args[argc - 1]; ++argc)
        argv[argc] = (char *)args[argc - 1];
    if (pipe(out) || pipe(err))
        return;
    fflush(stdout);
    pid = fork();
    if (!pid) {
        int sink = broken ? open("/dev/null", O_RDONLY) : out[1];
        dup2(sink, 1);
        dup2(err[1], 2);
        close(out[0]);
        close(err[0]);
        /* No flush here: native_main must do it. */
        _exit(native_main(argc, argv, table, size));
    }
    close(out[1]);
    close(err[1]);
    r->outn = t_drain(out[0], r->out, sizeof(r->out) - 1);
    r->errn = t_drain(err[0], r->err, sizeof(r->err) - 1);
    if (pid > 0 && waitpid(pid, &status, 0) == pid)
        r->status = WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status);
}

static void t_expect(const char *const *args, const PlanTable *t, size_t size,
                     int broken, const char *out, const char *err, int status)
{
    static TReply r;
    int ok;
    t_run(args, t->bytes, size, broken, &r);
    ok = r.status == status && r.outn == strlen(out) && r.errn == strlen(err) &&
         !memcmp(r.out, out, r.outn) && !memcmp(r.err, err, r.errn);
    t_check(ok, args[0] && args[1] && args[2] ? args[2] : "short command");
    if (!ok)
        printf("  exit %d, want %d\n  out  %s\n  want %s\n  err  %s\n  want %s\n",
               r.status, status, r.out, out, r.err, err);
}

static void t_parser(void)
{
    static char *all[] = {"x", "--root", "D", "build", "--force", "--check-det",
                          "--keep-going", "--events", "F", "T", NULL};
    static char *why[] = {"x", "--root", "D", "explain", "--force", "--x", NULL};
    static char *dry[] = {"x", "--root", "D", "dry-run", "F", "T", NULL};
    static char *act[] = {"x", "--root", "D", "perform", "F", "T", NULL};
    Invocation inv = {0};
    t_check(command_arguments(8, all, 0, &inv) == 1 && inv.op == FILE_BUILD &&
            inv.options.force && inv.options.repeat && inv.options.keep_going &&
            inv.options.events && !inv.file && !inv.target && !inv.location &&
            !strcmp(inv.root, "D"), "runner, all options");
    memset(&inv, 0, sizeof(inv));
    t_check(command_arguments(6, why, 0, &inv) == 1 && inv.op == EXPLAIN &&
            inv.options.force && inv.location == why[5], "runner, explain");
    memset(&inv, 0, sizeof(inv));
    t_check(command_arguments(4, dry, 0, &inv) == 1 && inv.op == DRY_RUN &&
            !inv.options.force && !inv.location, "runner, no option");
    t_check(!command_arguments(6, dry, 0, &inv), "runner, FILE and TARGET");
    t_check(!command_arguments(4, act, 0, &inv), "runner, perform");
    memset(&inv, 0, sizeof(inv));
    t_check(file_arguments(10, all, &inv) == 1 && inv.options.events &&
            inv.file == all[8] && inv.target == all[9], "langc, all options");
    memset(&inv, 0, sizeof(inv));
    t_check(file_arguments(6, act, &inv) == 1 && inv.op == PERFORM, "langc, perform");
    t_check(!file_arguments(5, dry, &inv), "langc, no TARGET");
    t_check(!file_arguments(4, dry, &inv), "langc, no FILE");
}

static void t_commands(const char *work)
{
    static const char *const usage[][8] = {
        {NULL},
        {"--root"},
        {"dry-run"},
        {"--root", T_NO},
        {"--root", "", "dry-run"},
        {"--rooty", T_NO, "dry-run"},
        {"--db", "x", "--root", T_NO, "dry-run"},
        {"--root", T_NO, ""},
        {"--root", T_NO, "memory"},
        {"--root", T_NO, "perform"},
        {"--root", T_NO, "perform", "main"},
        {"--root", T_NO, "dry-run", "extra"},
        {"--root", T_NO, "dry-run", ""},
        {"--root", T_NO, "dry-run", "plan.kiln", "app"},
        {"--root", T_NO, "dry-run", "--keep-going"},
        {"--root", T_NO, "dry-run", "--check-det", "--force"},
        {"--root", T_NO, "dry-run", "--force", "--force"},
        {"--root", T_NO, "build", "plan.kiln"},
        {"--root", T_NO, "build", "--events", "--keep-going"},
        {"--root", T_NO, "explain"},
        {"--root", T_NO, "explain", "--force"},
        {"--root", T_NO, "explain", "output/app.o", "extra"},
        {"--root", T_NO, "explain", "plan.kiln", "app", "output/app.o"},
        {"--root", T_NO, "impact"},
        {"--root", T_NO, "impact", "--force", "output/app.o"}
    };
    static const char *const unknown[][8] = {
        {"--root", T_NO, "explain", "--x"},
        {"--root", T_NO, "explain", ""},
        {"--root", T_NO, "explain", "output/none"},
        {"--root", T_NO, "explain", "source/s/a.c"},
        {"--root", T_NO, "explain", "--force", "--force"},
        {"--root", T_NO, "impact", ""},
        {"--root", T_NO, "impact", "--force"},
        {"--root", T_NO, "impact", "source/none"}
    };
    static const char *const from[][8] = {
        {"--root", T_NO, "impact", "source/s/a.c"},
        {"--root", T_NO, "impact", "output/o/left.o"},
        {"--root", T_NO, "impact", "source/s/h"}
    };
    static const char *const reach[] = {
        "{\"schema\":\"kiln-impact-v1\",\"target\":\"all\",\"location\":\"source/s/a.c\","
        "\"slots\":[[\"base\",0],[\"left\",1],[\"right\",2],[\"top\",3],[\"again\",1]],"
        "\"reachable\":[0,1,2,3]}\n",
        "{\"schema\":\"kiln-impact-v1\",\"target\":\"all\",\"location\":\"output/o/left.o\","
        "\"slots\":[[\"base\",0],[\"left\",1],[\"right\",2],[\"top\",3],[\"again\",1]],"
        "\"reachable\":[3]}\n",
        "{\"schema\":\"kiln-impact-v1\",\"target\":\"all\",\"location\":\"source/s/h\","
        "\"slots\":[[\"base\",0],[\"left\",1],[\"right\",2],[\"top\",3],[\"again\",1]],"
        "\"reachable\":[2,3]}\n"
    };
    const char *dry[8] = {"--root", T_NO, "dry-run", NULL};
    char tree[4096];
    static PlanTable bad;
    unsigned i;
    for (i = 0; i < sizeof(usage) / sizeof(usage[0]); ++i)
        t_expect(usage[i], &t_w1, t_w1.count, 0, "", t_usage, 2);
    for (i = 0; i < sizeof(unknown) / sizeof(unknown[0]); ++i)
        t_expect(unknown[i], &t_w1, t_w1.count, 0, t_loc, t_loc_err, 1);
    for (i = 0; i < 3; ++i)
        t_expect(from[i], &t_w5, t_w5.count, 0, reach[i], "", 0);
    t_expect(from[0], &t_w5, t_w5.count, 1, "",
             "langc: IO: cannot write the result\n", 2);

    /* Usage comes before the table, and the table before LOC. */
    t_expect(dry, &t_w1, t_w1.count - 1, 0, t_bad_table, "", 1);
    t_expect(dry, &t_w1, 0, 0, t_bad_table, "", 1);
    t_expect(dry, &t_w1, t_w1.count + 1, 0, t_bad_table, "", 1);
    t_expect(unknown[0], &t_w1, 12, 0, t_bad_table, "", 1);
    t_expect(usage[1], &t_w1, 12, 0, "", t_usage, 2);
    memcpy(&bad, &t_w1, sizeof(bad));
    bad.bytes[0] = 'k';
    t_expect(dry, &bad, bad.count, 0, t_bad_table, "", 1);
    memcpy(&bad, &t_w1, sizeof(bad));
    bad.bytes[8] = 2;
    t_expect(dry, &bad, bad.count, 0, t_bad_table, "", 1);
    memcpy(&bad, &t_w1, sizeof(bad));
    bad.bytes[19] = BUILD_SLOTS + 1;
    t_expect(dry, &bad, bad.count, 0, t_bad_table, "", 1);
    memcpy(&bad, &t_w1, sizeof(bad));
    bad.bytes[12] = 0;
    bad.bytes[13] = 1;
    t_expect(dry, &bad, bad.count, 0, t_bad_table, "", 1);

    if (snprintf(tree, sizeof(tree), "%s/tree-%ld", work, (long)getpid()) >=
        (int)sizeof(tree)) {
        t_check(0, "work path");
        return;
    }
    t_check(!mkdir(tree, 0777), "new tree");
    dry[1] = tree;
    t_expect(dry, &t_w1, t_w1.count, 0,
             "{\"schema\":\"kiln-dry-v1\",\"target\":\"app\",\"slots\":[[\"main\",0]],"
             "\"hit\":[],\"will-run\":[],\"may-run\":[],\"blocked\":[0],"
             "\"faults\":[[0,\"Tool\",\"NotFound\"]]}\n", "", 0);
    /* rmdir needs an empty folder: the query wrote nothing. */
    t_check(!rmdir(tree), "tree is still empty");
    t_expect(dry, &t_w1, t_w1.count, 0,
             "{\"schema\":\"kiln-host-v1\",\"error\":\"NotFound\"}\n", "", 1);
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fputs("usage: runner WORK\n", stderr);
        return 2;
    }
    t_parser();
    t_tables();
    t_commands(argv[1]);
    printf("s10 runner: %u checks, %u failed\n", t_checks, t_failed);
    return t_failed != 0;
}
