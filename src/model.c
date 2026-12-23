/* A pure reference. All facts about the outside world are values in
   ModelInput. No step reads a file, obtains a clock or starts a tool. */
#include "build.h"

#include <string.h>

#define BIT(i) (1u << (i))

/* At the declared maxima the command uses fewer than 4096 bytes.
   The second record has at most 18 digest fields. Use explicit lengths
   and little-endian words. The bytes of a C struct are never a key. */
typedef struct {
    unsigned char data[4096];
    size_t used;
    int full;
} Record;

static void field(Record *r, unsigned v)
{
    unsigned i;
    if (sizeof(r->data) - r->used < 4) {
        r->full = 1;
        return;
    }
    for (i = 0; i < 4; ++i)
        r->data[r->used++] = (unsigned char)(v >> (8 * i));
}

static void text_field(Record *r, const char *s)
{
    size_t n = strlen(s);
    field(r, (unsigned)n);
    if (sizeof(r->data) - r->used < n) {
        r->full = 1;
        return;
    }
    memcpy(r->data + r->used, s, n);
    r->used += n;
}

static void location_field(Record *r, const Location *loc)
{
    field(r, loc->source);
    text_field(r, loc->path);
}

static int command_key(const BuildRule *rule, Digest *out)
{
    Record r = {0};
    const BuildCmd *c = &rule->cmd;
    unsigned i;
    text_field(&r, "kiln-command-v1");
    text_field(&r, c->tool.path);
    field(&r, c->tool.deterministic);
    location_field(&r, &c->cwd);
    field(&r, c->seconds);
    field(&r, c->stdout_cap);
    field(&r, c->stderr_cap);
    field(&r, c->envc);
    for (i = 0; i < c->envc; ++i) {
        text_field(&r, c->env[i].name);
        text_field(&r, c->env[i].value);
    }
    field(&r, c->argc);
    for (i = 0; i < c->argc; ++i) {
        field(&r, c->args[i].kind);
        location_field(&r, &c->args[i].loc);
    }
    field(&r, rule->count);
    for (i = 0; i < rule->count; ++i)
        location_field(&r, &rule->outputs[i]);
    if (r.full)
        return 0;
    sha3_256(out->hex, r.data, r.used);
    return 1;
}

static int same_digest(const Digest *a, const Digest *b)
{
    return !strcmp(a->hex, b->hex);
}

/* The explicit source snapshot is a partial map. There is no rule for
   choosing between bindings of the same location. */
static int valid_sources(const ModelInput *in)
{
    unsigned i, j;
    if (in->count > BUILD_SOURCES)
        return 0;
    for (i = 0; i < in->count; ++i) {
        const Location *x = &in->source[i].loc;
        if (!x->source)
            return 0;
        for (j = 0; j < i; ++j)
            if (same_location(x, &in->source[j].loc))
                return 0;
    }
    return 1;
}

static const ModelFile *source_at(const ModelInput *in, const Location *loc)
{
    unsigned i;
    for (i = 0; i < in->count; ++i)
        if (same_location(&in->source[i].loc, loc))
            return &in->source[i];
    return NULL;
}

/* The old entries are reusable by content even when slot numbers
   change. Only the current run can supply a produced input. */
static const ModelEntry *hit(const ModelInput *in, const ModelEntry *candidate)
{
    unsigned i;
    for (i = 0; i < BUILD_SLOTS; ++i) {
        const ModelEntry *e = &in->prior.entry[i];
        if (e->present && same_digest(&candidate->key, &e->key))
            return e;
    }
    return NULL;
}

static int prepare(const BuildGraph *g, const ModelInput *in, unsigned key,
                   const ModelStore *current, ModelEntry *e)
{
    Record r = {0};
    const BuildRule *rule = &g->rule[key];
    const BuildCmd *cmd = &rule->cmd;
    unsigned i;
    memset(e, 0, sizeof(*e));
    if (!command_key(rule, &e->command))
        return 0;
    e->tool = cmd->tool.digest;
    text_field(&r, "kiln-action-v1");
    text_field(&r, e->tool.hex);
    text_field(&r, e->command.hex);
    for (i = 0; i < cmd->argc; ++i) {
        const BuildArg *arg = &cmd->args[i];
        const ModelFile *read;
        if (!build_read(arg->kind))
            continue;
        if (arg->loc.source) {
            read = source_at(in, &arg->loc);
            if (!read && arg->kind != ARG_DISCOVER)
                return 0;
        } else {
            unsigned index;
            int producer = build_owner(g, &arg->loc, &index);
            const ModelEntry *prior;
            if (producer < 0)
                return 0;
            prior = &current->entry[producer];
            if (!prior->present || index >= prior->count)
                return 0;
            read = &prior->outputs[index];
            if (!same_location(&arg->loc, &read->loc))
                return 0;
        }
        /* An absent candidate has an empty field. Even an empty file
           has a full digest. Keep both in their argument position. */
        e->reads[e->inputs].loc = arg->loc;
        if (read)
            e->reads[e->inputs].digest = read->digest;
        text_field(&r, e->reads[e->inputs++].digest.hex);
    }
    if (r.full)
        return 0;
    sha3_256(e->key.hex, r.data, r.used);
    return 1;
}

static int missing_source(const BuildCmd *cmd, const ModelInput *in)
{
    unsigned i;
    for (i = 0; i < cmd->argc; ++i) {
        const BuildArg *a = &cmd->args[i];
        if ((a->kind == ARG_READ || a->kind == ARG_PACK) &&
            a->loc.source && !source_at(in, &a->loc))
            return 1;
    }
    return 0;
}

int model_predict(const BuildGraph *g, const ModelInput *in, Prediction *p)
{
    ModelStore current = {0};
    unsigned rank, i;
    *p = (Prediction){0};
    if (!valid_sources(in) || g->count > BUILD_SLOTS)
        return 0;
    for (rank = 0; rank < g->count; ++rank) {
        for (i = 0; i < g->count; ++i) {
            const BuildCmd *cmd = &g->rule[i].cmd;
            ModelEntry *entry = &current.entry[i];
            const ModelEntry *known;
            if (!(g->keys & BIT(i)) || g->rank[i] != rank)
                continue;
            if ((g->needs[i] & p->blocked) || missing_source(cmd, in)) {
                p->blocked |= BIT(i);
            } else if (g->needs[i] & ~p->hit) {
                p->may |= BIT(i);
            } else {
                if (!prepare(g, in, i, &current, entry))
                    return 0;
                known = cmd->tool.deterministic ? hit(in, entry) : NULL;
                if (known) {
                    *entry = *known;
                    p->hit |= BIT(i);
                } else {
                    p->will |= BIT(i);
                }
            }
        }
    }
    return (p->hit | p->will | p->may | p->blocked) == g->keys;
}

static ModelStatus validate(const BuildRule *r, const ModelOutcome *out, ModelEntry *e)
{
    unsigned i, j, seen = 0;
    if (out->status != SUCCESS)
        return out->status;
    if (out->count > BUILD_OUTPUTS)
        return UNDECLARED_WRITE;
    for (i = 0; i < out->count; ++i) {
        const ModelFile *write = &out->writes[i];
        for (j = 0; j < r->count; ++j)
            if (same_location(&r->outputs[j], &write->loc))
                break;
        if (j == r->count)
            return UNDECLARED_WRITE;
        if (seen & BIT(j))
            return DUPLICATE_WRITE;
        seen |= BIT(j);
        e->outputs[j] = *write;
        e->outputs[j].time = 0;
    }
    if (seen != BIT(r->count) - 1)
        return MISSING_OUTPUT;
    e->count = r->count;
    e->present = 1;
    return SUCCESS;
}

static void reason(ModelReason *why, const BuildCmd *cmd, const ModelEntry *old,
                   const ModelEntry *now)
{
    unsigned i;
    if (!cmd->tool.deterministic) {
        why->kind = VOLATILE_TOOL;
        strcpy(why->name, cmd->tool.path);
    } else if (!old->present) {
        why->kind = NO_ENTRY;
    } else if (!same_digest(&old->tool, &now->tool)) {
        why->kind = TOOL_CHANGED;
        strcpy(why->name, cmd->tool.path);
        why->old = old->tool;
        why->now = now->tool;
    } else if (!same_digest(&old->command, &now->command)) {
        why->kind = CMD_CHANGED;
    } else {
        for (i = 0; i < now->inputs; ++i) {
            const ModelFile *a = &old->reads[i], *b = &now->reads[i];
            if (!same_digest(&a->digest, &b->digest)) {
                why->kind = b->loc.source ? SOURCE_CHANGED : UPSTREAM_CHANGED;
                strcpy(why->name, b->loc.path);
                why->old = a->digest;
                why->now = b->digest;
                break;
            }
        }
    }
}

/* A snapshot is indexed by the current action slots. Match old results
   by their entire destination list before comparing the command. This
   also drops stale slots after reordering, merging or removing actions.
   A read still needs a hit or success in this run. */
static void previous_results(const BuildGraph *g, const ModelStore *old, ModelStore *store)
{
    unsigned i, j, k;
    for (i = 0; i < g->count; ++i) {
        const BuildRule *r = &g->rule[i];
        if (!(g->keys & BIT(i)))
            continue;
        for (j = 0; j < BUILD_SLOTS; ++j) {
            const ModelEntry *e = &old->entry[j];
            if (!e->present || e->count != r->count)
                continue;
            for (k = 0; k < r->count; ++k)
                if (!same_location(&r->outputs[k], &e->outputs[k].loc))
                    break;
            if (k == r->count) {
                store->entry[i] = *e;
                break;
            }
        }
    }
}

/* Model the start and finish boundaries in the supplied order.
   All candidate writes are private until a successful finish. A miss
   never erases an older success for a different key on failure. */
int model_run(const BuildGraph *g, const ModelInput *in, const char *word, ModelResult *out)
{
    BuildIssue issue;
    BuildRun run;
    ModelStore current = {0};
    unsigned active = 0;
    int interrupted = 0;
    if (!valid_sources(in) || build_schedule(g, word, &run, &issue) != BUILD_OK)
        return 0;
    memset(out, 0, sizeof(*out));
    previous_results(g, &in->prior, &out->store);
    while (*word) {
        char event = *word++;
        unsigned i = *word++ - '0';
        const BuildRule *rule = &g->rule[i];
        const BuildCmd *cmd = &rule->cmd;
        ModelEntry *entry = &current.entry[i];
        if (event == '+') {
            const ModelEntry *known;
            if (interrupted || (g->needs[i] & (out->failed | out->blocked))) {
                out->blocked |= BIT(i);
                out->status[i] = BLOCKED;
                continue;
            }
            if (missing_source(cmd, in)) {
                out->blocked |= BIT(i);
                out->status[i] = MISSING_SOURCE;
                continue;
            }
            if (!prepare(g, in, i, &current, entry))
                return 0;
            out->trace.starts |= BIT(i);
            out->trace.seen[i] = out->trace.finishes & g->needs[i];
            known = cmd->tool.deterministic ? hit(in, entry) : NULL;
            if (known) {
                out->hits |= BIT(i);
                out->reason[i].kind = HIT;
                *entry = *known;
            } else {
                out->executed |= BIT(i);
                reason(&out->reason[i], cmd, &out->store.entry[i], entry);
                if (++active > out->peak)
                    out->peak = active;
            }
        } else if (!(out->blocked & BIT(i))) {
            if (out->executed & BIT(i)) {
                --active;
                out->status[i] = interrupted ? INTERRUPTED :
                    validate(rule, &in->outcome[i], entry);
                if (out->status[i] == INTERRUPTED)
                    interrupted = 1;
            }
            if (out->status[i] == SUCCESS)
                out->store.entry[i] = *entry;
            else
                out->failed |= BIT(i);
            out->finished |= BIT(i);
            out->trace.finishes |= BIT(i);
        }
    }
    return !active && (out->finished | out->blocked) == g->keys;
}

const ModelEntry *model_outputs(const BuildGraph *g, const ModelStore *s, unsigned slot)
{
    const ModelEntry *e;
    if (slot >= g->count || g->key[slot] >= BUILD_SLOTS)
        return NULL;
    e = &s->entry[g->key[slot]];
    return e->present ? e : NULL;
}

int model_equal(const ModelStore *a, const ModelStore *b)
{
    unsigned i, j;
    for (i = 0; i < BUILD_SLOTS; ++i) {
        const ModelEntry *x = &a->entry[i], *y = &b->entry[i];
        if (x->present != y->present)
            return 0;
        if (!x->present)
            continue;
        if (!same_digest(&x->key, &y->key) || x->count != y->count)
            return 0;
        for (j = 0; j < x->count; ++j)
            if (!same_location(&x->outputs[j].loc, &y->outputs[j].loc) ||
                !same_digest(&x->outputs[j].digest, &y->outputs[j].digest))
                return 0;
    }
    return 1;
}
