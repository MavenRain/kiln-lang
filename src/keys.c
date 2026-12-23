/* Stream canonical fields. The independent S5 encoder builds its own
   bounded buffer. Neither encoder hashes C layout or file metadata. */
#include "runtime.h"

#include <string.h>

#define BIT(i) (1u << (i))

static void word(Sha3 *s, unsigned n)
{
    unsigned char le[4];
    unsigned i;
    for (i = 0; i < 4; ++i)
        le[i] = (unsigned char)(n >> (8 * i));
    sha3_feed(s, le, 4);
}

static void field(Sha3 *s, const char *text)
{
    size_t n = strlen(text);
    word(s, (unsigned)n);
    sha3_feed(s, text, n);
}

static void location(Sha3 *s, const Location *loc)
{
    word(s, loc->source);
    field(s, loc->path);
}

static void feed_destinations(Sha3 *s, const ActionRecord *r)
{
    unsigned i;
    word(s, r->count);
    for (i = 0; i < r->count; ++i)
        location(s, &r->outputs[i].loc);
}

void key_family(const ActionRecord *r, Digest *family)
{
    Sha3 s = {0};
    field(&s, "kiln-destinations-v1");
    feed_destinations(&s, r);
    sha3_finish(&s, family->hex);
}

static void command_hash(const BuildCmd *c, const ActionRecord *r,
                         unsigned envc, Digest *hash)
{
    Sha3 s = {0};
    unsigned i;
    field(&s, "kiln-command-v1");
    field(&s, c->tool.path);
    word(&s, c->tool.deterministic);
    location(&s, &c->cwd);
    word(&s, c->seconds);
    word(&s, c->stdout_cap);
    word(&s, c->stderr_cap);
    word(&s, envc);
    for (i = 0; i < envc; ++i) {
        field(&s, c->env[i].name);
        field(&s, c->env[i].value);
    }
    word(&s, c->argc);
    for (i = 0; i < c->argc; ++i) {
        word(&s, c->args[i].kind);
        location(&s, &c->args[i].loc);
    }
    feed_destinations(&s, r);
    sha3_finish(&s, hash->hex);
}

void key_fields(const BuildRule *rule, ActionRecord *row)
{
    const BuildCmd *c = &rule->cmd;
    unsigned i;
    memset(row, 0, sizeof(*row));
    row->tool = c->tool.digest;
    row->count = rule->count;
    for (i = 0; i < row->count; ++i)
        row->outputs[i].loc = rule->outputs[i];
    row->envc = c->envc;
    for (i = 0; i < c->envc; ++i) {
        const char *v = c->env[i].value;
        strcpy(row->env[i].name, c->env[i].name);
        sha3_256(row->env[i].digest.hex, v, strlen(v));
    }
    for (i = 0; i < c->argc; ++i) {
        const BuildArg *a = &c->args[i];
        if (a->kind == ARG_DISCOVER)
            row->candidates |= BIT(row->inputs);
        if (build_read(a->kind))
            row->reads[row->inputs++].loc = a->loc;
    }
    command_hash(c, row, c->envc, &row->command);
    command_hash(c, row, 0, &row->pattern);
}

static unsigned size_of_set(unsigned mask)
{
    unsigned size = 0;
    while (mask) {
        mask &= mask - 1;
        ++size;
    }
    return size;
}

int key_finish(ActionRecord *r)
{
    Sha3 snapshot = {0}, action = {0};
    unsigned i, all, n;
    if (r->inputs > BUILD_ARGS || !r->count || r->count > BUILD_OUTPUTS)
        return 0;
    all = BIT(r->inputs) - 1;
    if ((r->available | r->candidates) != all || (r->found & ~(r->candidates & r->available)))
        return 0;
    field(&snapshot, r->candidates ? "kiln-snapshot-v2" : "kiln-action-v1");
    field(&snapshot, r->tool.hex);
    field(&snapshot, r->command.hex);
    n = size_of_set(r->candidates);
    if (n)
        word(&snapshot, r->inputs - n);
    for (i = 0; i < r->inputs; ++i)
        if (!(r->candidates & BIT(i)))
            field(&snapshot, r->reads[i].digest.hex);
    if (!n) {
        sha3_finish(&snapshot, r->snapshot.hex);
        r->key = r->snapshot;
        return 1;
    }
    word(&snapshot, n);
    for (i = 0; i < r->inputs; ++i) {
        if (r->candidates & BIT(i)) {
            location(&snapshot, &r->reads[i].loc);
            word(&snapshot, !!(r->available & BIT(i)));
            if (r->available & BIT(i))
                field(&snapshot, r->reads[i].digest.hex);
        }
    }
    sha3_finish(&snapshot, r->snapshot.hex);
    field(&action, "kiln-action-v2");
    field(&action, r->snapshot.hex);
    word(&action, size_of_set(r->found));
    for (i = 0; i < r->inputs; ++i) {
        if (r->found & BIT(i)) {
            location(&action, &r->reads[i].loc);
            field(&action, r->reads[i].digest.hex);
        }
    }
    sha3_finish(&action, r->key.hex);
    return 1;
}
