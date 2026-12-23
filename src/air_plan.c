/* Public plan and statement codec. A plan has holes of fixed length
   for all literal arguments and binding values. */
#include "air_internal.h"
#include <string.h>

typedef struct {
    const unsigned char *in;
    unsigned char *out, *hole;
    size_t pos, cap;
    AirError error;
} AirCodec;

const char *air_error(AirError e)
{
    static const char *const names[] = {
        "OK", "AIR_ARGUMENT", "AIR_LENGTH", "AIR_FORMAT", "AIR_PLAN",
        "AIR_SOURCES", "AIR_LIMIT", "AIR_OUTCOME", "AIR_FILE", "AIR_WITNESS",
        "AIR_DENOMINATOR", "AIR_BALANCE", "AIR_CONSTRAINT", "AIR_MEMORY",
        "AIR_ENTROPY", "AIR_HEADER", "AIR_COIN", "AIR_RESIDUE", "AIR_PATH",
        "AIR_QUOTIENT", "AIR_FOLD", "AIR_FINAL"
    };
    return (unsigned)e < sizeof(names) / sizeof(names[0]) ? names[e] : "AIR_UNKNOWN";
}

static const char hex_digits[] = "0123456789abcdef";

int air_from_hex(const Digest *d, ZkDigest *out)
{
    unsigned i;
    if (d->hex[64])
        return 0;
    for (i = 0; i < 32; ++i) {
        const char *hi = strchr(hex_digits, d->hex[2*i]);
        const char *lo = strchr(hex_digits, d->hex[2*i+1]);
        if (!hi || !lo || !*hi || !*lo)
            return 0;
        out->bytes[i] = (unsigned)((hi-hex_digits)*16 + (lo-hex_digits));
    }
    return 1;
}

void air_hex(ZkDigest d, Digest *out)
{
    unsigned i;
    for (i = 0; i < 32; ++i) {
        out->hex[2*i] = hex_digits[d.bytes[i] >> 4];
        out->hex[2*i+1] = hex_digits[d.bytes[i] & 15];
    }
    out->hex[64] = 0;
}

static int room(AirCodec *a, size_t n)
{
    if (!a->error && n > a->cap - a->pos)
        a->error = AIR_LENGTH;
    return !a->error;
}

static void raw(AirCodec *a, void *data, size_t n)
{
    if (!room(a, n))
        return;
    if (a->in)
        memcpy(data, a->in+a->pos, n);
    else
        memcpy(a->out+a->pos, data, n);
    a->pos += n;
}

static void marker(AirCodec *a, const char *value)
{
    size_t n = strlen(value);
    if (!room(a, n))
        return;
    if (a->in) {
        if (memcmp(a->in+a->pos, value, n))
            a->error = AIR_FORMAT;
    } else
        memcpy(a->out+a->pos, value, n);
    a->pos += n;
}

static unsigned word(AirCodec *a, unsigned v, unsigned max)
{
    if (!room(a, 4))
        return 0;
    if (a->in)
        v = zk_read(a->in+a->pos);
    if (v > max) {
        a->error = AIR_PLAN;
        return 0;
    }
    if (!a->in)
        zk_word(a->out+a->pos, v);
    a->pos += 4;
    return v;
}

static void text(AirCodec *a, char *s, unsigned limit, int secret)
{
    unsigned n = 0, i;
    if (!a->in) {
        const char *end = memchr(s, 0, limit+1);
        if (!end) {
            if (!a->error)
                a->error = AIR_PLAN;
            return;
        }
        n = (unsigned)(end-s);
    }
    n = word(a, n, limit);
    if (!room(a, n))
        return;
    for (i = 0; i < n; ++i) {
        if (a->in) {
            unsigned char c = a->in[a->pos+i];
            if (secret && c) {
                a->error = AIR_FORMAT;
                return;
            }
            s[i] = secret ? '*' : (char)c;
        }
        if ((unsigned char)s[i] < 32 || (unsigned char)s[i] > 126) {
            a->error = AIR_PLAN;
            return;
        }
        if (!a->in) {
            a->out[a->pos+i] = secret && !a->hole ? 0 : (unsigned char)s[i];
            if (a->hole)
                a->hole[a->pos+i] = secret;
        }
    }
    s[n] = 0;
    a->pos += n;
}

static int letter(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static int digit(char c)
{
    return c >= '0' && c <= '9';
}

static int path(const char *s, int tool)
{
    unsigned segments = 0;
    const char *start;
    if (tool && *s++ != '/')
        return 0;
    start = s;
    for (;;) {
        size_t n = strcspn(s, "/"), i;
        if (!n || (n == 1 && *s == '.') || (n == 2 && !memcmp(s, "..", 2)))
            return 0;
        for (i = 0; i < n; ++i)
            if (!letter(s[i]) && !digit(s[i]) && s[i] != '.' && s[i] != '-')
                return 0;
        ++segments;
        if (!tool && segments == 1) {
            if (n > BUILD_NAME || !s[n])
                return 0;
            start = s+n+1;
        }
        if (!s[n])
            return segments <= BUILD_DEPTH + !tool && strlen(start) <= BUILD_TEXT;
        s += n+1;
    }
}

static void location(AirCodec *a, Location *l, int literal)
{
    l->source = word(a, l->source, !literal);
    text(a, l->path, literal ? BUILD_TEXT : BUILD_PATH, literal);
    if (!a->error && !literal && !path(l->path, 0))
        a->error = AIR_PLAN;
}

static void command(AirCodec *a, BuildRule *r)
{
    BuildCmd *c = &r->cmd;
    unsigned i, n;
    n = word(a, 15, 15);
    if (!a->error && n != 15)
        a->error = AIR_FORMAT;
    marker(a, "kiln-command-v1");
    text(a, c->tool.path, BUILD_TEXT+1, 0);
    c->tool.deterministic = word(a, c->tool.deterministic, 1);
    location(a, &c->cwd, 0);
    c->seconds = word(a, c->seconds, 65535);
    c->stdout_cap = word(a, c->stdout_cap, ACT_BYTES);
    c->stderr_cap = word(a, c->stderr_cap, ACT_BYTES);
    if (!a->error && (!c->seconds || !path(c->tool.path, 1)))
        a->error = AIR_PLAN;
    c->envc = word(a, c->envc, BUILD_ENV);
    for (i = 0; i < c->envc && !a->error; ++i) {
        char *key = c->env[i].name;
        unsigned j;
        text(a, key, BUILD_NAME, 0);
        text(a, c->env[i].value, BUILD_TEXT, 1);
        if (a->error)
            return;
        if (!letter(*key) || (i && strcmp(c->env[i-1].name, key) >= 0))
            a->error = AIR_PLAN;
        for (j = 1; key[j] && !a->error; ++j)
            if (!letter(key[j]) && !digit(key[j]))
                a->error = AIR_PLAN;
    }
    c->argc = word(a, c->argc, BUILD_ARGS);
    for (i = 0; i < c->argc && !a->error; ++i) {
        BuildArg *b = &c->args[i];
        b->kind = word(a, b->kind, ARG_PACK);
        location(a, &b->loc, b->kind == ARG_LITERAL);
        if (!a->error && (b->kind == ARG_PACK || b->kind == ARG_DISCOVER) &&
            !b->loc.source)
            a->error = AIR_PLAN;
    }
    r->count = word(a, r->count, BUILD_OUTPUTS);
    for (i = 0; i < r->count && !a->error; ++i)
        location(a, &r->outputs[i], 0);
}

int air_command(const BuildRule *rule, AirCommand *out)
{
    BuildRule r = *rule;
    AirCodec a = {NULL, out->bytes, out->hole, 0, AIR_BODY, AIR_OK};
    memset(out, 0, sizeof(*out));
    command(&a, &r);
    out->n = (unsigned)a.pos;
    return !a.error;
}

static void plan(AirCodec *a, BuildGraph *g)
{
    unsigned i;
    marker(a, "KILNPLN1");
    g->capacity = word(a, g->capacity, BUILD_SLOTS);
    g->worker_cap = word(a, g->worker_cap, BUILD_SLOTS);
    g->count = word(a, g->count, g->capacity);
    g->workers = word(a, g->workers, g->worker_cap);
    for (i = 0; i < g->count && !a->error; ++i) {
        Digest *d = &g->rule[i].cmd.tool.digest;
        ZkDigest h;
        if (!a->in && !air_from_hex(d, &h)) {
            a->error = AIR_PLAN;
            return;
        }
        raw(a, &h, 32);
        if (a->in && !a->error)
            air_hex(h, d);
        command(a, &g->rule[i]);
    }
}

AirError air_plan_hash(const BuildGraph *graph, ZkDigest *out)
{
    BuildGraph g = *graph;
    unsigned char buf[AIR_PUBLIC_CAP];
    AirCodec a = {NULL, buf, NULL, 0, sizeof(buf), AIR_OK};
    plan(&a, &g);
    if (!a.error)
        *out = zk_raw_hash(buf, (ZkLength){a.pos});
    return a.error;
}

AirError air_index(BuildGraph *g, AirFiles *index)
{
    BuildIssue issue;
    unsigned i, j;
    if (g->count > BUILD_SLOTS)
        return AIR_PLAN;
    for (i = 0; i < g->count; ++i) {
        AirCommand c;
        ZkDigest tool;
        if (!air_command(&g->rule[i], &c) ||
            !air_from_hex(&g->rule[i].cmd.tool.digest, &tool))
            return AIR_PLAN;
    }
    if (build_graph(g, &issue) != BUILD_OK)
        return AIR_PLAN;
    memset(index, 0, sizeof(*index));
    for (i = 0; i < g->count; ++i) {
        const BuildCmd *c = &g->rule[i].cmd;
        if (g->key[i] != i)
            continue;
        ++index->jobs;
        for (j = 0; j < c->argc; ++j) {
            const BuildArg *arg = &c->args[j];
            unsigned h;
            if (!build_read(arg->kind) || !arg->loc.source)
                continue;
            for (h = 0; h < index->sources; ++h)
                if (same_location(&index->source[h], &arg->loc))
                    break;
            if (h == index->sources) {
                if (h == AIR_SOURCES_MAX)
                    return AIR_SOURCES;
                index->source[index->sources++] = arg->loc;
            }
        }
    }
    index->files = index->sources;
    for (i = 0; i < g->count; ++i) {
        if (g->key[i] == i) {
            index->output[i] = index->files;
            index->files += g->rule[i].count;
        } else
            index->output[i] = index->output[g->key[i]];
    }
    return AIR_OK;
}

int air_locate(const BuildGraph *g, const AirFiles *f, const Location *loc)
{
    unsigned i;
    int owner;
    if (loc->source) {
        for (i = 0; i < f->sources; ++i)
            if (same_location(&f->source[i], loc))
                return i;
        return -1;
    }
    owner = build_owner(g, loc, &i);
    return owner < 0 ? -1 : (int)(f->output[owner]+i);
}

AirError air_options(const BuildGraph *g, const AirOptions *o)
{
    unsigned i;
    if ((unsigned)o->mode > AIR_BYTES || o->force > 1 || o->repeat > 1)
        return AIR_OUTCOME;
    for (i = 0; i < BUILD_SLOTS; ++i) {
        const AirOutcome *a = &o->step[i];
        const BuildCmd *c = &g->rule[i].cmd;
        unsigned mask = 0, j, n = 0;
        if (!(g->keys & (1u << i))) {
            if (a->decision || a->found)
                return AIR_OUTCOME;
            continue;
        }
        for (j = 0; j < c->argc; ++j) {
            if (c->args[j].kind == ARG_DISCOVER) {
                unsigned prev;
                /* A manifest lists a path once. Stage validation
                   records the first candidate with that path. */
                for (prev = 0; prev < j; ++prev)
                    if (c->args[prev].kind == ARG_DISCOVER &&
                        same_location(&c->args[prev].loc, &c->args[j].loc))
                        break;
                if (prev == j)
                    mask |= 1u << n;
            }
            if (build_read(c->args[j].kind))
                ++n;
        }
        if (a->found & ~mask)
            return AIR_OUTCOME;
        if (a->decision == AIR_HIT) {
            if (o->force || !c->tool.deterministic)
                return AIR_OUTCOME;
        } else if (a->decision != (o->repeat ? AIR_REPEAT : AIR_RUN))
            return AIR_OUTCOME;
    }
    return AIR_OK;
}

static void statement(AirCodec *a, AirStatement *s)
{
    AirFiles index;
    AirOptions *o = &s->options;
    unsigned i;
    marker(a, "KILNAIR1");
    plan(a, &s->graph);
    o->mode = word(a, o->mode, UINT32_MAX);
    o->force = word(a, o->force, UINT32_MAX);
    o->repeat = word(a, o->repeat, UINT32_MAX);
    for (i = 0; i < BUILD_SLOTS; ++i) {
        o->step[i].decision = word(a, o->step[i].decision, UINT32_MAX);
        o->step[i].found = word(a, o->step[i].found, UINT32_MAX);
    }
    raw(a, &s->plan, 32);
    raw(a, &s->source, 32);
    raw(a, &s->cache, 32);
    raw(a, &s->output, 32);
    if (!a->error)
        a->error = air_index(&s->graph, &index);
    if (!a->error)
        a->error = air_options(&s->graph, o);
}

AirError air_encode(const AirStatement *s, unsigned char *out, size_t cap, size_t *n)
{
    AirStatement copy;
    unsigned char buf[AIR_PUBLIC_CAP];
    AirCodec a = {NULL, buf, NULL, 0, sizeof(buf), AIR_OK};
    if (!s || !out || !n)
        return AIR_ARGUMENT;
    copy = *s;
    statement(&a, &copy);
    if (a.error)
        return a.error;
    if (a.pos > cap)
        return AIR_LENGTH;
    memcpy(out, buf, a.pos);
    *n = a.pos;
    return AIR_OK;
}

AirError air_decode(const unsigned char *data, size_t n, AirStatement *s)
{
    AirStatement copy = {0};
    AirCodec a = {data, NULL, NULL, 0, n, AIR_OK};
    if (!data || !s)
        return AIR_ARGUMENT;
    if (n > AIR_PUBLIC_CAP)
        return AIR_LENGTH;
    statement(&a, &copy);
    if (a.error)
        return a.error;
    if (a.pos != n)
        return AIR_LENGTH;
    *s = copy;
    return AIR_OK;
}

AirError air_size(unsigned used, AirShape *out)
{
    AirShape a = {0};
    size_t query;
    unsigned j;
    if (!out)
        return AIR_ARGUMENT;
    if (used > AIR_ROWS_MAX)
        return AIR_LIMIT;
    a.used = used;
    for (a.m = AIR_ROWS_MIN; a.m < used; a.m *= 2)
        ;
    a.n = 16*a.m;
    for (j = a.n; j > 1; j /= 2)
        ++a.h;
    a.rounds = a.h-3;
    query = 4*(64 + 8*AIR_MAIN + 32*a.h) + 4*(64 + 16*AIR_LOOKUP + 32*a.h)
          + 2*(64 + 16*AIR_MASKED + 32*a.h);
    for (j = 1; j < a.rounds; ++j)
        query += 2*(80 + 32*(a.h-j));
    a.bytes = 48 + 32*(a.rounds+1) + AIR_QUERIES*query;
    if (a.bytes > AIR_PROOF_CAP)
        return AIR_LIMIT;
    *out = a;
    return AIR_OK;
}
