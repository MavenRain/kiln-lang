#ifndef KILN_DOMAIN_H
#define KILN_DOMAIN_H

#include "../src/runtime.h"
#include "files.h"

#define BIT(i) (1u << (i))

static Digest copy_tool(int root, const char *name, const char *logical)
{
    char path[128];
    Digest d;
    int here = open(".", O_RDONLY | O_DIRECTORY);
    NEED(here >= 0 && fs_digest(here, name, &d) == FS_OK);
    snprintf(path, sizeof(path), "bin%s", logical);
    NEED(fs_copy(here, name, root, path, 0700, &d) == FS_OK);
    NEED(!close(here));
    return d;
}

static void argument(BuildRule *r, ArgKind kind, const char *text, int source)
{
    BuildArg *a;
    NEED(r->cmd.argc < BUILD_ARGS);
    a = &r->cmd.args[r->cmd.argc++];
    a->kind = kind;
    a->loc = path_of(text, source);
    if (kind == ARG_WRITE) {
        NEED(r->count < BUILD_OUTPUTS);
        r->outputs[r->count++] = a->loc;
    }
}

static void action(BuildRule *r, Digest d, const char *mode)
{
    memset(r, 0, sizeof(*r));
    r->cmd.tool.deterministic = 1;
    r->cmd.tool.digest = d;
    strcpy(r->cmd.tool.path, "/tools/cc");
    /* A busy host can need more than 5 seconds to start a process.
       The limit is only for an action that hangs. */
    r->cmd.seconds = 60;
    r->cmd.stdout_cap = r->cmd.stderr_cap = 256;
    r->cmd.cwd = path_of("obj/work", 0);
    argument(r, ARG_LITERAL, mode, 0);
}

static unsigned population(unsigned mask)
{
    unsigned n = 0;
    for (; mask; mask &= mask - 1)
        ++n;
    return n;
}

static void partition(const BuildGraph *g, const Prediction *p)
{
    NEED((p->will | p->may | p->hit | p->blocked) == g->keys);
    NEED(population(g->keys) == population(p->will) + population(p->may) +
         population(p->hit) + population(p->blocked));
}

static void bounds(const BuildGraph *g, const Prediction *p, const LiveRun *r)
{
    unsigned i;
    partition(g, p);
    NEED(!(r->executed & ~(p->will | p->may)));
    if (r->status == RUN_OK) {
        NEED(!(p->will & ~r->executed));
        NEED(r->done == g->keys && r->hits == (g->keys ^ r->executed));
    }
    for (i = 0; i < g->count; ++i) {
        if (r->executed & BIT(i)) {
            NEED(r->step[i].reason.kind >= WHY_NONE_FOUND);
            NEED(r->step[i].reason.kind <= WHY_FORCE);
            NEED(r->step[i].starts > 0);
        } else {
            NEED(!r->step[i].starts);
        }
        if (r->hits & BIT(i))
            NEED(r->step[i].reason.kind == WHY_HIT);
    }
}

static void same_outputs(int a, int b, const BuildGraph *g,
                         const LiveRun *x, const LiveRun *y)
{
    unsigned i;
    NEED(x->status == y->status);
    NEED(x->done == y->done);
    for (i = 0; i < g->count; ++i) {
        unsigned j;
        const ActionRecord *p = &x->step[i].row, *q = &y->step[i].row;
        if (!(x->done & BIT(i)))
            continue;
        NEED(!strcmp(p->key.hex, q->key.hex));
        NEED(p->count == g->rule[i].count && p->count == q->count);
        NEED(p->found == q->found);
        for (j = 0; j < p->count; ++j) {
            unsigned char buf[1024];
            char path[FS_PATH];
            Digest actual;
            unsigned used;
            NEED(same_location(&p->outputs[j].loc, &q->outputs[j].loc));
            NEED(fs_location(&p->outputs[j].loc, path) == FS_OK);
            NEED(!strcmp(p->outputs[j].digest.hex, q->outputs[j].digest.hex));
            NEED(fs_read(a, path, buf, sizeof(buf), &used) == FS_OK);
            exact_file(b, path, buf, used);
            sha3_256(actual.hex, buf, used);
            NEED(!strcmp(actual.hex, p->outputs[j].digest.hex));
        }
    }
}

#endif
