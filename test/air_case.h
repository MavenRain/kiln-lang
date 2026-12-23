#ifndef KILN_AIR_CASE_H
#define KILN_AIR_CASE_H

#include "../src/air_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EXPECT(c) do { if (!(c)) { \
    fprintf(stderr, "air %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); \
} } while (0)

static void expect_hash(ZkDigest d, const char *answer)
{
    char buf[65];
    unsigned i;
    for (i = 0; i < 32; ++i)
        sprintf(buf + 2*i, "%02x", d.bytes[i]);
    if (strcmp(buf, answer)) {
        fprintf(stderr, "expected %s got %s\n", answer, buf);
        exit(1);
    }
}

static void example(AirWitness *w, AirOptions *o, int diamond)
{
    static const char *names[] = {"obj/a.o", "obj/b.o", "obj/c.o", "obj/app"};
    static const char *data[] = {"A", "B#old", "A", "AB", "A", "ABA"};
    unsigned i;
    BuildGraph *g = &w->graph;
    memset(w, 0, sizeof(*w));
    memset(o, 0, sizeof(*o));
    o->mode = AIR_BYTES;
    for (i = 0; i < 128; ++i)
        w->blind[i/32].bytes[i%32] = i;
    g->workers = g->worker_cap = diamond ? 2 : 1;
    if (!diamond)
        return;
    g->count = g->capacity = 4;
    for (i = 0; i < 4; ++i) {
        BuildRule *r = &g->rule[i];
        BuildCmd *c = &r->cmd;
        BuildArg *a = c->args;
        strcpy(c->tool.path, "/tools/cc");
        strcpy(c->tool.digest.hex,
               "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
        c->tool.deterministic = 1;
        strcpy(c->cwd.path, "obj/work");
        c->seconds = 30;
        c->stdout_cap = 1024;
        c->stderr_cap = 512;
        c->envc = 1;
        strcpy(c->env[0].name, "LANG");
        strcpy(c->env[0].value, "C");
        a->kind = ARG_READ;
        strcpy(a->loc.path, i ? names[i == 3] : "src/seed.c");
        a++->loc.source = !i;
        if (i%2) {
            a->kind = ARG_READ;
            strcpy(a->loc.path, i == 1 ? "src/comment.c" : names[2]);
            a++->loc.source = i == 1;
        }
        r->count = 1;
        strcpy(r->outputs[0].path, names[i]);
        a->kind = ARG_WRITE;
        a->loc = r->outputs[0];
        c->argc = 2 + i%2;
        o->step[i].decision = AIR_RUN;
    }
    for (i = 0; i < 6; ++i) {
        w->file[i].n = strlen(data[i]);
        memcpy(w->file[i].bytes, data[i], w->file[i].n);
    }
    strcpy(w->visits, "+0-0+1+2-2-1+3-3");
}

#endif
