/* Expand the public graph. Both sides use this layout. There are no
   witness values or random challenges in the routing algorithm. */
#include "air_internal.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
    AirCircuit *c;
    AirPort msg[AIR_BODY];
    unsigned length, file[AIR_FILES], snapshot[BUILD_SLOTS];
    AirError error;
} Layout;

static unsigned append(Layout *p, AirOp op)
{
    unsigned i = p->c->shape.used;
    if (i >= AIR_ROWS_MAX || p->error) {
        if (!p->error)
            p->error = AIR_LIMIT;
        return 0;
    }
    ++p->c->shape.used;
    p->c->row[i].op = op;
    return i;
}

static void put(Layout *p, AirPort b)
{
    if (p->error)
        return;
    if (p->length >= AIR_BODY) {
        p->error = AIR_LIMIT;
        return;
    }
    p->msg[p->length++] = b;
}

static AirPort fixed_byte(unsigned char x)
{
    return (AirPort){0, 0, 1, x, 0};
}

static void bytes(Layout *p, const void *data, unsigned n)
{
    unsigned i;
    const unsigned char *b = data;
    for (i = 0; i < n; ++i)
        put(p, fixed_byte(b[i]));
}

static void word(Layout *p, unsigned n)
{
    unsigned char b[4];
    zk_word(b, n);
    bytes(p, b, 4);
}

static void text(Layout *p, const char *s)
{
    word(p, (unsigned)strlen(s));
    bytes(p, s, (unsigned)strlen(s));
}

static void location(Layout *p, const Location *l)
{
    word(p, l->source);
    text(p, l->path);
}

static AirPort read_byte(unsigned i, unsigned j)
{
    return (AirPort){1 + AIR_PORTS*i + j, 1, 0, 0, 0};
}

static void read_range(Layout *p, unsigned i, unsigned start, unsigned n)
{
    unsigned j;
    for (j = 0; j < n; ++j)
        put(p, read_byte(i, start+j));
}

static void digest(Layout *p, unsigned i)
{
    read_range(p, i, 0, 32);
}

static void hex_field(Layout *p, unsigned i)
{
    word(p, 64);
    read_range(p, i, 32, 64);
}

static void tagged(Layout *p, const char *tag, unsigned blind)
{
    bytes(p, tag, 4);
    read_range(p, AIR_BLINDS, 32*blind, 32);
}

static void rounds(Layout *p)
{
    unsigned r;
    for (r = 0; r < 24 && !p->error; ++r) {
        unsigned j = append(p, AIR_ROUND);
        if (!p->error)
            p->c->row[j].arg = r;
    }
}

/* Reserve uses the largest legal manifest for this plan. The hash
   itself always ends at the block with the genuine SHA3 padding. */
static unsigned hash_message(Layout *p, const ZkDigest *expect, unsigned slot,
                             unsigned reserve)
{
    unsigned offset, i, out, blocks = p->length / AIR_PORTS + 1;
    unsigned n = blocks * AIR_PORTS;
    if (reserve < blocks)
        reserve = blocks;
    put(p, fixed_byte(6));
    while (!p->error && p->length < n)
        put(p, fixed_byte(0));
    if (p->error)
        return 0;
    p->msg[n-1].value |= 128;
    for (offset = 0; offset < n; offset += AIR_PORTS) {
        unsigned pos = append(p, AIR_ABSORB);
        AirRow *row;
        if (p->error)
            return 0;
        row = &p->c->row[pos];
        row->first = !offset;
        row->arg = slot;
        row->offset = offset;
        memcpy(row->port, p->msg+offset, sizeof(row->port));
        rounds(p);
    }
    out = append(p, AIR_RESULT);
    if (expect && !p->error)
        for (i = 0; i < 32; ++i)
            p->c->row[out].port[i] = fixed_byte(expect->bytes[i]);
    for (i = 0; i < 25*(reserve-blocks) && !p->error; ++i)
        append(p, AIR_PAD);
    p->length = 0;
    return out;
}

static void files(Layout *p)
{
    unsigned i, j;
    for (i = 0; i < p->c->index.files && !p->error; ++i) {
        int file = p->c->public.options.mode == AIR_BYTES;
        unsigned at = append(p, file ? AIR_FILE_BLOCK : AIR_INPUT);
        if (p->error)
            return;
        p->c->row[at].arg = i;
        if (file) {
            rounds(p);
            p->file[i] = append(p, AIR_RESULT);
        } else {
            p->file[i] = at;
            for (j = 0; j < 25; ++j)
                append(p, AIR_PAD);
        }
    }
}

static void commands(Layout *p)
{
    unsigned i, j;
    ZkDigest shape;
    AirCircuit *c = p->c;
    const BuildGraph *g = &c->public.graph;
    if (p->error)
        return;
    p->error = air_plan_hash(g, &shape);
    if (p->error)
        return;
    for (i = 0; i < g->count && !p->error; ++i) {
        AirCommand a;
        if (g->key[i] != i)
            continue;
        if (!air_command(&g->rule[i], &a)) {
            p->error = AIR_PLAN;
            return;
        }
        for (j = 0; j < a.n; ++j)
            put(p, a.hole[j] ? (AirPort){0, 0, 0, 0, 1} : fixed_byte(a.bytes[j]));
        c->command[i] = hash_message(p, NULL, i, 0);
    }
    tagged(p, "K9PL", 0);
    bytes(p, &shape, 32);
    for (i = 0; i < g->count; ++i)
        if (g->key[i] == i)
            digest(p, c->command[i]);
    c->plan = hash_message(p, &c->public.plan, BUILD_SLOTS, 0);
}

static void inventory(Layout *p)
{
    AirCircuit *c = p->c;
    unsigned i, n = c->index.sources, count = 1, level[AIR_SOURCES_MAX] = {0};
    ZkDigest zero = {{0}};
    while (count < n)
        count *= 2;
    for (i = 0; n && i < count && !p->error; ++i) {
        bytes(p, "K9SL", 4);
        word(p, i);
        if (i < n)
            digest(p, p->file[i]);
        else
            bytes(p, &zero, 32);
        level[i] = hash_message(p, NULL, BUILD_SLOTS, 0);
    }
    for (; count > 1 && !p->error; count /= 2) {
        for (i = 0; i < count; i += 2) {
            bytes(p, "K9SN", 4);
            digest(p, level[i]);
            digest(p, level[i+1]);
            level[i/2] = hash_message(p, NULL, BUILD_SLOTS, 0);
        }
    }
    tagged(p, "K9SR", 1);
    word(p, n);
    if (n)
        digest(p, level[0]);
    else
        bytes(p, &zero, 32);
    c->source = hash_message(p, &c->public.source, BUILD_SLOTS, 0);
    tagged(p, "K9CA", 2);
    for (i = 0; i < AIR_CACHE_SLOTS; ++i) {
        read_range(p, AIR_RECORD+i, 64, 1);
        read_range(p, AIR_RECORD+i, 0, 64);
    }
    c->cache = hash_message(p, &c->public.cache, BUILD_SLOTS, 0);
}

static void action(Layout *p, unsigned slot)
{
    AirCircuit *c = p->c;
    const BuildGraph *g = &c->public.graph;
    const BuildRule *r = &g->rule[slot];
    const BuildCmd *cmd = &r->cmd;
    const BuildArg *read[BUILD_ARGS];
    unsigned source[BUILD_ARGS], n = 0, candidates = 0, selected = 0, i;
    unsigned found = c->public.options.step[slot].found;
    for (i = 0; i < cmd->argc; ++i) {
        const BuildArg *a = &cmd->args[i];
        int index;
        if (!build_read(a->kind))
            continue;
        index = air_locate(g, &c->index, &a->loc);
        if (index < 0) {
            p->error = AIR_PLAN;
            return;
        }
        read[n] = a;
        source[n] = p->file[index];
        candidates += a->kind == ARG_DISCOVER;
        selected += (found >> n) & 1;
        ++n;
    }
    text(p, candidates ? "kiln-snapshot-v2" : "kiln-action-v1");
    text(p, cmd->tool.digest.hex);
    hex_field(p, c->command[slot]);
    if (candidates)
        word(p, n-candidates);
    for (i = 0; i < n; ++i)
        if (read[i]->kind != ARG_DISCOVER)
            hex_field(p, source[i]);
    if (candidates) {
        word(p, candidates);
        for (i = 0; i < n; ++i) {
            if (read[i]->kind != ARG_DISCOVER)
                continue;
            location(p, &read[i]->loc);
            word(p, 1);
            hex_field(p, source[i]);
        }
    }
    p->snapshot[slot] = hash_message(p, NULL, BUILD_SLOTS, 0);
    c->key[slot] = p->snapshot[slot];
    if (candidates) {
        unsigned largest;
        text(p, "kiln-action-v2");
        hex_field(p, p->snapshot[slot]);
        word(p, selected);
        largest = p->length;
        for (i = 0; i < n; ++i) {
            if (read[i]->kind != ARG_DISCOVER)
                continue;
            largest += 8 + (unsigned)strlen(read[i]->loc.path) + 68;
            if (found & (1u << i)) {
                location(p, &read[i]->loc);
                hex_field(p, source[i]);
            }
        }
        c->key[slot] = hash_message(p, NULL, BUILD_SLOTS, largest/AIR_PORTS+1);
    }
    bytes(p, "K9OB", 4);
    digest(p, c->key[slot]);
    word(p, r->count);
    for (i = 0; i < r->count; ++i)
        digest(p, p->file[c->index.output[slot]+i]);
    c->binding[slot] = hash_message(p, NULL, BUILD_SLOTS, 0);
}

static void compare(Layout *p, unsigned entry, unsigned other, int duplicate)
{
    unsigned k = append(p, duplicate ? AIR_DISTINCT : AIR_COMPARE);
    AirCircuit *c = p->c;
    AirRow *row = &c->row[k];
    const AirStatement *s = &c->public;
    unsigned j;
    if (p->error)
        return;
    for (j = 0; j < 64; ++j) {
        row->port[j] = read_byte(AIR_RECORD+entry, j);
        if (duplicate)
            row->port[64+j] = read_byte(AIR_RECORD+other, j);
        else
            row->port[64+j] = read_byte(j < 32 ? p->snapshot[other] : c->binding[other], j%32);
    }
    row->port[128] = read_byte(AIR_RECORD+entry, 64);
    if (duplicate)
        row->port[129] = read_byte(AIR_RECORD+other, 64);
    else {
        row->first = entry == 0;
        row->last = entry+1 == AIR_CACHE_SLOTS;
        row->eligible = s->graph.rule[other].cmd.tool.deterministic && !s->options.force;
        row->hit = s->options.step[other].decision == AIR_HIT;
    }
}

static unsigned representatives(const BuildGraph *g)
{
    unsigned i, n = 0;
    for (i = 0; i < g->count; ++i)
        n += g->key[i] == i;
    return n;
}

/* All blinder rows come first. A blinder row has arg 1 or more, because
   arg 0 is the row of the S9 blinders. Tag n opens binding n in slot order. */
static void link_tags(Layout *p, const AirTags *tags)
{
    AirCircuit *c = p->c;
    const BuildGraph *g = &c->public.graph;
    unsigned i, n = 0, first = c->shape.used;
    for (i = 0; i < tags->count && !p->error; i += AIR_LINK_BLINDS) {
        unsigned k = append(p, AIR_RANDOM);
        if (!p->error)
            c->row[k].arg = 1 + i/AIR_LINK_BLINDS;
    }
    for (i = 0; i < g->count && !p->error; ++i) {
        if (g->key[i] != i)
            continue;
        bytes(p, "K12T", 4);
        read_range(p, first + n/AIR_LINK_BLINDS, 32*(n%AIR_LINK_BLINDS), 32);
        digest(p, c->binding[i]);
        hash_message(p, &tags->tag[n], BUILD_SLOTS, 0);
        ++n;
    }
}

static AirError weights(AirCircuit *c)
{
    unsigned i, j;
    for (i = 0; i < c->shape.used; ++i) {
        for (j = 0; j < AIR_PORTS; ++j) {
            AirPort *p = &c->row[i].port[j], *s;
            unsigned id;
            if (p->weight != 1)
                continue;
            id = p->id-1;
            if (id/AIR_PORTS >= i)
                return AIR_PLAN;
            s = &c->row[id/AIR_PORTS].port[id%AIR_PORTS];
            if (s->weight > 0)
                return AIR_PLAN;
            s->id = p->id;
            --s->weight;
        }
    }
    return AIR_OK;
}

AirError air_compile(const AirStatement *s, AirCircuit *c)
{
    return air_compile_session(s, NULL, c);
}

/* With no tags the circuit is that of S9. */
AirError air_compile_session(const AirStatement *s, const AirTags *tags, AirCircuit *c)
{
    Layout p = {0};
    unsigned i, j;
    BuildGraph *g;
    if (!s || !c)
        return AIR_ARGUMENT;
    memset(c, 0, sizeof(*c));
    c->public = *s;
    g = &c->public.graph;
    p.c = c;
    p.error = air_index(g, &c->index);
    if (!p.error)
        p.error = air_options(g, &s->options);
    if (p.error)
        return p.error;
    if (tags && tags->count != representatives(g))
        return AIR_PLAN;
    c->tags = tags ? tags->count : 0;
    append(&p, AIR_RANDOM);
    for (i = 0; i < AIR_CACHE_SLOTS; ++i)
        append(&p, AIR_ENTRY);
    files(&p);
    commands(&p);
    inventory(&p);
    for (i = 0; i < g->count && !p.error; ++i)
        if (i == g->key[i])
            action(&p, i);
    tagged(&p, "K9OU", 3);
    bytes(&p, &s->plan, 32);
    for (i = 0; i < g->count; ++i)
        if (i == g->key[i])
            digest(&p, c->binding[i]);
    c->output = hash_message(&p, &s->output, BUILD_SLOTS, 0);
    for (i = 0; i < AIR_CACHE_SLOTS; ++i)
        for (j = i+1; j < AIR_CACHE_SLOTS; ++j)
            compare(&p, i, j, 1);
    for (i = 0; i < g->count; ++i)
        if (i == g->key[i])
            for (j = 0; j < AIR_CACHE_SLOTS; ++j)
                compare(&p, j, i, 0);
    for (i = 0; i < 2*c->index.jobs && !p.error; ++i) {
        unsigned k = append(&p, AIR_EVENT);
        if (!p.error) {
            c->row[k].arg = i;
            c->row[k].first = !i;
            c->row[k].last = i+1 == 2*c->index.jobs;
        }
    }
    if (tags)
        link_tags(&p, tags);
    if (p.error)
        return p.error;
    p.error = weights(c);
    return p.error ? p.error : air_size(c->shape.used, &c->shape);
}

AirError air_shape(const AirStatement *s, AirShape *out)
{
    AirCircuit *c;
    AirError e;
    if (!out || !s)
        return AIR_ARGUMENT;
    c = malloc(sizeof(*c));
    if (!c)
        return AIR_MEMORY;
    e = air_compile(s, c);
    if (!e)
        *out = c->shape;
    free(c);
    return e;
}

AirError air_count(const BuildGraph *graph, AirShape *out)
{
    AirFiles index;
    AirStatement s = {0};
    AirError e;
    unsigned i;
    if (!graph || !out)
        return AIR_ARGUMENT;
    s.graph = *graph;
    e = air_index(&s.graph, &index);
    if (e)
        return e;
    for (i = 0; i < s.graph.count; ++i)
        if (i == s.graph.key[i])
            s.options.step[i].decision = AIR_RUN;
    return air_shape(&s, out);
}
