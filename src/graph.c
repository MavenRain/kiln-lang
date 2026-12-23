/* Pure graph closure. Action equality compares fields, never a name,
   a digest of an unverified claim, or padding in a C struct. */
#include "build.h"

#include <string.h>

#define BIT(i) (1u << (i))

int same_location(const Location *a, const Location *b)
{
    return a->source == b->source && !strcmp(a->path, b->path);
}

int same_action(const BuildRule *a, const BuildRule *b)
{
    const BuildCmd *x = &a->cmd, *y = &b->cmd;
    unsigned i;
    if (a->count != b->count || x->argc != y->argc || x->envc != y->envc ||
        x->seconds != y->seconds || x->stdout_cap != y->stdout_cap ||
        x->stderr_cap != y->stderr_cap || !same_location(&x->cwd, &y->cwd) ||
        x->tool.deterministic != y->tool.deterministic ||
        strcmp(x->tool.digest.hex, y->tool.digest.hex) ||
        strcmp(x->tool.path, y->tool.path))
        return 0;
    for (i = 0; i < x->envc; ++i)
        if (strcmp(x->env[i].name, y->env[i].name) ||
            strcmp(x->env[i].value, y->env[i].value))
            return 0;
    for (i = 0; i < x->argc; ++i)
        if (x->args[i].kind != y->args[i].kind ||
            !same_location(&x->args[i].loc, &y->args[i].loc))
            return 0;
    for (i = 0; i < a->count; ++i)
        if (!same_location(&a->outputs[i], &b->outputs[i]))
            return 0;
    return 1;
}

static int output_index(const BuildRule *r, const Location *loc)
{
    unsigned j;
    for (j = 0; j < r->count; ++j)
        if (same_location(loc, &r->outputs[j]))
            return j;
    return -1;
}

int build_read(ArgKind kind)
{
    return kind == ARG_READ || kind == ARG_DISCOVER || kind == ARG_PACK;
}

int build_permits(const BuildRule *rule, ActKind op, const Location *loc)
{
    unsigned i;
    if (op == ACT_WRITE || op == ACT_REMOVE)
        return !loc->source && output_index(rule, loc) >= 0;
    if (op != ACT_READ && op != ACT_DIGEST && op != ACT_LIST)
        return 0;
    for (i = 0; i < rule->cmd.argc; ++i) {
        const BuildArg *a = &rule->cmd.args[i];
        if (build_read(a->kind) && same_location(&a->loc, loc))
            return 1;
    }
    return 0;
}

int build_owner(const BuildGraph *g, const Location *loc, unsigned *index)
{
    unsigned i;
    for (i = 0; i < g->count; ++i) {
        int j;
        if (!(g->keys & BIT(i)))
            continue;
        j = output_index(&g->rule[i], loc);
        if (j >= 0) {
            if (index)
                *index = j;
            return i;
        }
    }
    return -1;
}

BuildFault build_rule(const BuildRule *r, BuildIssue *issue)
{
    unsigned i, packages = 0;
    if (!r->count)
        return BUILD_NO_OUTPUT;
    if (r->count > BUILD_OUTPUTS || r->cmd.argc > BUILD_ARGS ||
        r->cmd.envc > BUILD_ENV)
        return BUILD_CAP;
    for (i = 0; i < r->count; ++i) {
        const Location *loc = &r->outputs[i];
        issue->loc = loc->path;
        if (loc->source)
            return BUILD_SOURCE;
        if (output_index(r, loc) != (int)i)
            return BUILD_REPEAT_OUTPUT;
    }
    for (i = 0; i < r->cmd.argc; ++i) {
        const BuildArg *a = &r->cmd.args[i];
        if (a->kind == ARG_PACK && (++packages > 1 || !a->loc.source))
            return BUILD_CAP;
        if (a->kind != ARG_WRITE)
            continue;
        issue->loc = a->loc.path;
        if (a->loc.source)
            return BUILD_SOURCE;
        if (output_index(r, &a->loc) < 0)
            return BUILD_UNDECLARED;
    }
    return BUILD_OK;
}

typedef struct {
    unsigned active, done, depth, path[BUILD_SLOTS];
    const char *via[BUILD_SLOTS][BUILD_SLOTS];
} Walk;

/* Follow producer to reader. A back edge cuts the current stack down
   to the actual cycle, including the location for its closing edge.
   The active stack contains at most one entry per key. */
static int visit(const BuildGraph *g, Walk *w, unsigned i, BuildIssue *issue)
{
    unsigned j;
    if (w->done & BIT(i))
        return 1;
    if (w->active & BIT(i)) {
        unsigned first = 0;
        while (w->path[first] != i)
            ++first;
        issue->length = w->depth - first;
        for (j = first; j < w->depth; ++j) {
            unsigned next = j + 1 == w->depth ? i : w->path[j+1];
            issue->loop[j-first] = w->path[j];
            issue->via[j-first] = w->via[w->path[j]][next];
        }
        return 0;
    }
    w->active |= BIT(i);
    w->path[w->depth++] = i;
    for (j = 0; j < g->count; ++j)
        if ((g->needs[j] & BIT(i)) && !visit(g, w, j, issue))
            return 0;
    --w->depth;
    w->active &= ~BIT(i);
    w->done |= BIT(i);
    return 1;
}

BuildFault build_graph(BuildGraph *g, BuildIssue *issue)
{
    Walk w = {0};
    unsigned i, j, remaining, rank;
    *issue = (BuildIssue){0};
    if (g->capacity > BUILD_SLOTS || g->count > g->capacity ||
        !g->workers || g->workers > g->worker_cap || g->worker_cap > BUILD_SLOTS)
        return BUILD_CAP;
    g->keys = 0;
    memset(g->needs, 0, sizeof(g->needs));
    memset(g->rank, 0, sizeof(g->rank));
    for (i = 0; i < g->count; ++i) {
        const BuildRule *r = &g->rule[i];
        BuildFault code;
        issue->a = i;
        code = build_rule(r, issue);
        if (code != BUILD_OK)
            return code;
        for (j = 0; j < i; ++j)
            if (same_action(r, &g->rule[j]))
                break;
        g->key[i] = j;
        if (j < i)
            continue;
        for (j = 0; j < r->count; ++j) {
            int owner = build_owner(g, &r->outputs[j], NULL);
            if (owner >= 0) {
                issue->a = owner;
                issue->b = i;
                issue->loc = r->outputs[j].path;
                return BUILD_DUP_OUTPUT;
            }
        }
        g->keys |= BIT(i);
    }
    for (i = 0; i < g->count; ++i) {
        const BuildCmd *c = &g->rule[i].cmd;
        if (g->key[i] != i)
            continue;
        for (j = 0; j < c->argc; ++j) {
            const BuildArg *a = &c->args[j];
            int owner;
            if (a->kind != ARG_READ || a->loc.source)
                continue;
            owner = build_owner(g, &a->loc, NULL);
            if (owner < 0) {
                issue->a = i;
                issue->loc = a->loc.path;
                return BUILD_MISSING;
            }
            w.via[owner][i] = a->loc.path;
            g->needs[i] |= BIT(owner);
        }
    }
    remaining = g->keys;
    for (rank = 0; remaining && rank < g->count; ++rank) {
        unsigned ready = 0;
        for (i = 0; i < g->count; ++i)
            if ((remaining & BIT(i)) && !(g->needs[i] & remaining)) {
                g->rank[i] = rank;
                ready |= BIT(i);
            }
        if (!ready) {
            for (i = 0; i < g->count; ++i)
                if ((remaining & BIT(i)) && !visit(g, &w, i, issue))
                    return BUILD_CYCLE;
            return BUILD_CYCLE;
        }
        remaining &= ~ready;
    }
    for (i = 0; i < g->count; ++i)
        g->rank[i] = g->rank[g->key[i]];
    return BUILD_OK;
}

int build_plan(const BuildGraph *g, BuildPlan *plan)
{
    unsigned done = 0;
    *plan = (BuildPlan){0};
    if (!g->workers || g->workers > BUILD_SLOTS || g->count > BUILD_SLOTS)
        return 0;
    while (done != g->keys) {
        unsigned batch = 0, slots = g->workers, rank, i;
        for (rank = 0; rank < g->count && slots; ++rank) {
            for (i = 0; i < g->count && slots; ++i) {
                if ((g->keys & ~done & BIT(i)) && g->rank[i] == rank &&
                    !(g->needs[i] & ~done)) {
                    batch |= BIT(i);
                    --slots;
                }
            }
        }
        if (!batch || plan->count >= BUILD_SLOTS)
            return 0;
        plan->batch[plan->count++] = batch;
        done |= batch;
    }
    return 1;
}

BuildFault build_schedule(const BuildGraph *g, const char *events, BuildRun *run,
                          BuildIssue *issue)
{
    unsigned t = 0, busy = 0, active = 0;
    Summary *s = &run->trace;
    *run = (BuildRun){0};
    *issue = (BuildIssue){0};
    if (!g->workers || g->workers > BUILD_SLOTS || g->count > BUILD_SLOTS)
        return BUILD_CAP;
    while (*events) {
        char sign = *events++;
        unsigned i, lane;
        issue->a = t + 1;
        if ((sign != '+' && sign != '-') || *events < '0' || *events > '7')
            return BUILD_EVENT;
        i = *events++ - '0';
        if (!(g->keys & BIT(i)))
            return BUILD_EVENT;
        issue->b = i;
        if (sign == '+') {
            if (s->starts & BIT(i))
                return BUILD_REPEAT;
            if (g->needs[i] & ~s->finishes)
                return BUILD_EARLY;
            if (active >= g->workers)
                return BUILD_BUSY;
            for (lane = 0; busy & BIT(lane); ++lane)
                ;
            run->lane[i] = lane;
            run->start[i] = t;
            run->done[i] = s->finishes;
            s->starts |= BIT(i);
            s->seen[i] = s->finishes & g->needs[i];
            busy |= BIT(lane);
            if (++active > run->peak)
                run->peak = active;
        } else {
            if (!(s->starts & ~s->finishes & BIT(i)))
                return BUILD_INACTIVE;
            run->finish[i] = t;
            s->finishes |= BIT(i);
            busy &= ~BIT(run->lane[i]);
            --active;
        }
        run->busy[++t] = busy;
    }
    return s->finishes == g->keys ? BUILD_OK : BUILD_INCOMPLETE;
}
