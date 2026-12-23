/* The plan table writer of `langc build` against the separate encoder in
   table.h. The domain is each accepted graph of ../graphs.c and the largest
   plan that a check can give. This file includes main.c, so it can call the
   static writer. It starts no process. */
#define main langc_main
#include "../../src/main.c"
#undef main

#include "../domain.h"
#include "table.h"

enum {
    GUARD = 64,
    GUARD_BYTE = 0xa5,
    WORD = 4,
    /* The largest sizes, from the limits in build.h and syntax.h. */
    FULL_PLACE = WORD + BUILD_PATH + WORD,
    FULL_TOOL = WORD + BUILD_TEXT + 1 + WORD + HASH_LEN + WORD,
    FULL_ENV = WORD + BUILD_ENV * (WORD + BUILD_NAME + WORD + BUILD_TEXT),
    FULL_ARGS = WORD + BUILD_ARGS * (WORD + FULL_PLACE),
    FULL_OUTPUTS = WORD + BUILD_OUTPUTS * FULL_PLACE,
    FULL_SLOT = WORD + MAX_NAME + FULL_TOOL + FULL_PLACE + 3 * WORD + FULL_ENV +
                FULL_ARGS + FULL_OUTPUTS,
    FULL_HEAD = 8 + WORD + WORD + 4 * WORD, /* without the target */
    FULL_TABLE = FULL_HEAD + BUILD_SLOTS * FULL_SLOT
};

static Digest digest;
static PlanRequest request;
static PlanTable want;
static unsigned char got[NATIVE_TABLE + MAX_NAME + GUARD];
static unsigned accepted, refused, tables, swept;

/* The writer gives `size` for this cap and writes nothing after the cap: the
   first byte there is the guard byte, and each byte is equal to the next. */
static void capped(size_t cap, size_t size)
{
    NEED(cap + GUARD <= sizeof(got));
    memset(got, GUARD_BYTE, sizeof(got));
    NEED(plan_table(&request, got, cap) == size);
    NEED(got[cap] == GUARD_BYTE);
    NEED(!memcmp(got + cap, got + cap + 1, sizeof(got) - cap - 1));
}

/* Each cap that is too small for the plan in `want`. */
static void small_caps(void)
{
    size_t cap;
    for (cap = 0; cap < want.count; ++cap)
        capped(cap, 0);
    ++swept;
}

static void same_table(void)
{
#ifdef S10_FAULT
    request.graph.rule[0].cmd.stderr_cap ^= 1;
#endif
    want_plan(&want, &request);
#ifdef S10_FAULT
    request.graph.rule[0].cmd.stderr_cap ^= 1;
#endif
    capped(want.count - 1, 0);
    capped(want.count, want.count);
    NEED(!memcmp(got, want.bytes, want.count));
    ++tables;
}

/* The same graph as relation() in ../graphs.c, but with a fixed tool digest. */
static void relation(unsigned n, unsigned k, unsigned mask)
{
    static const char *const names[] = {"obj/a", "obj/b", "obj/c", "obj/d"};
    static const char *const modes[] = {"nodeA", "nodeB", "nodeC", "nodeD"};
    BuildGraph *g = &request.graph;
    BuildIssue issue;
    BuildFault code;
    unsigned i, j;
    memset(&request, 0, sizeof(request));
    request.target = "graph";
    g->count = g->capacity = n;
    g->workers = g->worker_cap = k;
    for (i = 0; i < n; ++i) {
        action(&g->rule[i], digest, modes[i]);
        strcpy(request.name[i], names[i]);
        for (j = 0; j < n; ++j)
            if (mask & BIT(i * n + j))
                argument(&g->rule[i], ARG_READ, names[j], 0);
        argument(&g->rule[i], ARG_WRITE, names[i], 0);
    }
    code = build_graph(g, &issue);
    if (code == BUILD_CYCLE) {
        ++refused;
        return;
    }
    NEED(code == BUILD_OK);
    same_table();
    if (!mask)
        small_caps();
    ++accepted;
}

/* A text of n bytes. Two letters at the end make it different for each index
   below 676, in increasing order. */
static void fill(char *text, size_t n, unsigned index)
{
    memset(text, 'x', n);
    text[n - 2] = (char)('a' + index / 26);
    text[n - 1] = (char)('a' + index % 26);
    text[n] = 0;
}

/* A root of the largest size, a slash and a path of the largest size. */
static void full_place(Location *loc, unsigned index, int source)
{
    fill(loc->path, BUILD_PATH, index);
    loc->path[BUILD_NAME] = '/';
    loc->source = source;
}

static void full_rule(BuildRule *r, unsigned slot)
{
    BuildCmd *c = &r->cmd;
    unsigned i;
    fill(c->tool.path, BUILD_TEXT + 1, slot);
    c->tool.path[0] = '/';
    c->tool.digest = digest;
    c->tool.deterministic = 1;
    full_place(&c->cwd, 0, 1);
    c->seconds = c->stdout_cap = c->stderr_cap = CAPACITY_BOUND;
    c->envc = BUILD_ENV;
    for (i = 0; i < BUILD_ENV; ++i) {
        fill(c->env[i].name, BUILD_NAME, i);
        fill(c->env[i].value, BUILD_TEXT, i);
    }
    c->argc = BUILD_ARGS;
    for (i = 0; i < BUILD_ARGS; ++i) {
        c->args[i].kind = ARG_READ;
        full_place(&c->args[i].loc, i, 1);
    }
    r->count = BUILD_OUTPUTS;
    for (i = 0; i < BUILD_OUTPUTS; ++i)
        full_place(&r->outputs[i], slot * BUILD_OUTPUTS + i, 0);
}

/* The largest plan. build_graph accepts it, the size is the sum of the
   limits, and it fits in the buffer that build_command gives. */
static void full_plan(void)
{
    static char target[MAX_NAME + 1];
    BuildGraph *g = &request.graph;
    BuildIssue issue;
    unsigned i;
    memset(&request, 0, sizeof(request));
    fill(target, MAX_NAME, 0);
    request.target = target;
    g->count = g->capacity = g->workers = g->worker_cap = BUILD_SLOTS;
    for (i = 0; i < BUILD_SLOTS; ++i) {
        fill(request.name[i], MAX_NAME, i);
        full_rule(&g->rule[i], i);
    }
    NEED(build_graph(g, &issue) == BUILD_OK && g->keys == BIT(BUILD_SLOTS) - 1);
    same_table();
    NEED(want.count == FULL_TABLE + MAX_NAME);
    NEED(FULL_TABLE <= NATIVE_TABLE);
    capped(NATIVE_TABLE + strlen(target), want.count);
    NEED(!memcmp(got, want.bytes, want.count));
}

int main(void)
{
    static const unsigned dags[] = {1, 1, 3, 25, 543};
    unsigned n, k, m;
    sha3_256(digest.hex, "cc", 2);
    for (n = 0; n <= 4; ++n)
        for (k = 1; k <= 3; ++k) {
            unsigned before = accepted;
            for (m = 0; m < BIT(n * n); ++m)
                relation(n, k, m);
            NEED(accepted - before == dags[n]);
        }
    NEED(accepted == 1719 && refused == 196482 && tables == accepted);
    NEED(swept == 15); /* the graph without edges, for each n and k */
    printf("s10 emitter tables: ok (%u accepted graphs with equal bytes and caps, "
           "%u cyclic)\n", accepted, refused);
    full_plan();
    NEED(tables == accepted + 1);
    printf("s10 largest table: ok (%u bytes + %u for the target, buffer %u + target)\n",
           (unsigned)FULL_TABLE, (unsigned)MAX_NAME, (unsigned)NATIVE_TABLE);
    return 0;
}
