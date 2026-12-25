/* Witness generation only. Nothing in this file is needed to verify. */
#include "air_internal.h"
#include <string.h>

static void store_bits(ZkFp *v, uint64_t value, unsigned n)
{
    unsigned i;
    for (i = 0; i < n; ++i)
        v[i].v = (value >> i) & 1;
}

static void store_bytes(ZkFp *v, const unsigned char *p, unsigned count)
{
    unsigned i;
    for (i = 0; i < count; ++i)
        store_bits(v + 8*i, p[i], 8);
}

static unsigned read_bits(const ZkFp *v, unsigned n)
{
    unsigned a = 0, i;
    for (i = 0; i < n; ++i)
        a |= (unsigned)v[i].v << i;
    return a;
}

static unsigned nibble(const AirMain *row, unsigned n)
{
    return read_bits(row->x + 4*(n^1), 4);
}

static void hex_flags(AirMain *row)
{
    unsigned i;
    for (i = 0; i < 64; ++i)
        row->x[AIR_V+i].v = nibble(row, i) >= 10;
}

static unsigned char value(const AirCircuit *c, const AirMain *all, unsigned id)
{
    unsigned i = (id-1)/AIR_PORTS, j = (id-1)%AIR_PORTS;
    AirOp op = c->row[i].op;
    if ((op == AIR_RESULT || op == AIR_INPUT) && j >= 32)
        return "0123456789abcdef"[nibble(all+i, j-32)];
    return read_bits(all[i].x+8*j, 8);
}

static uint64_t rot(uint64_t a, unsigned n)
{
    return n ? a << n | a >> (64-n) : a;
}

static void state_bits(AirMain *row, const uint64_t state[25])
{
    unsigned i;
    for (i = 0; i < 25; ++i)
        store_bits(row->x+64*i, state[i], 64);
}

static void keccak_round(AirMain *row, uint64_t state[25], unsigned round)
{
    uint64_t c[5], permuted[25];
    unsigned x, y;
    for (x = 0; x < 5; ++x)
        c[x] = state[x]^state[x+5]^state[x+10]^state[x+15]^state[x+20];
    for (x = 0; x < 5; ++x) {
        uint64_t d = c[(x+4)%5]^rot(c[(x+1)%5], 1);
        store_bits(row->x+AIR_V+64*x, c[x], 64);
        store_bits(row->x+AIR_V+320+64*x, c[x]^d, 64);
        for (y = 0; y < 5; ++y) {
            unsigned i = x+5*y;
            state[i] ^= d;
            permuted[y+5*((2*x+3*y)%5)] = rot(state[i], air_rho[i]);
        }
    }
    state_bits(row, state);
    for (y = 0; y < 25; y += 5)
        for (x = 0; x < 5; ++x)
            state[y+x] = permuted[y+x] ^
                (~permuted[y+(x+1)%5] & permuted[y+(x+2)%5]);
    state[0] ^= air_iota[round];
}

static void absorb(AirMain *row, uint64_t state[25], const unsigned char *block)
{
    unsigned i;
    store_bytes(row->x+AIR_V, block, AIR_PORTS);
    for (i = 0; i < AIR_PORTS; ++i)
        state[i/8] ^= (uint64_t)block[i] << (8*(i%8));
}

static AirError message(const AirCircuit *c, const AirWitness *w, AirMain *all,
                        uint64_t state[25], unsigned i, AirTraceWork *work)
{
    unsigned char block[AIR_PORTS];
    const AirRow *r = &c->row[i];
    AirCommand cmd;
    unsigned j;
    if (r->first)
        memset(state, 0, 25*sizeof(*state));
    state_bits(all+i, state);
    if (r->arg < BUILD_SLOTS && !air_command(&w->graph.rule[r->arg], &cmd))
        return AIR_WITNESS;
    for (j = 0; j < AIR_PORTS; ++j) {
        const AirPort *b = &r->port[j];
        if (b->secret) {
            unsigned pos = r->offset+j;
            if (r->arg >= BUILD_SLOTS || pos >= cmd.n || !cmd.hole[pos])
                return AIR_WITNESS;
            block[j] = cmd.bytes[pos];
            if (!zk_inv((ZkFp){127-block[j]}, all[i].x+AIR_J+j))
                return AIR_WITNESS;
            ++work->inversions;
        } else if (b->fixed)
            block[j] = b->value;
        else
            block[j] = value(c, all, b->id);
    }
    absorb(all+i, state, block);
    return AIR_OK;
}

static AirError comparison(const AirCircuit *c, AirMain *all, unsigned i, unsigned *total,
                           AirTraceWork *work)
{
    const AirRow *r = &c->row[i];
    ZkFp *x = all[i].x;
    unsigned j, prefix;
    for (j = 0; j < 130; ++j)
        if (r->port[j].id)
            store_bits(x+8*j, value(c, all, r->port[j].id), 8);
    prefix = (unsigned)x[1024].v;
    for (j = 0; j < 8; ++j) {
        ZkFp a = {read_bits(x+32*j, 32)}, b = {read_bits(x+512+32*j, 32)};
        ZkFp same = {a.v == b.v}, inv;
        /* Invert one on equality. The constrained inverse cell is
           still zero in that case. Do the same work for all limbs. */
        if (!zk_inv(zk_fadd(zk_fsub(a,b), same), &inv))
            return AIR_DENOMINATOR;
        ++work->inversions;
        x[AIR_J+j] = zk_fmul(inv, (ZkFp){1-same.v});
        x[AIR_V+j] = same;
        prefix &= same.v;
        x[AIR_V+8+j].v = prefix;
    }
    if (r->op == AIR_COMPARE) {
        if (r->first)
            *total = 0;
        x[AIR_COUNT].v = *total;
        *total += prefix;
    }
    return AIR_OK;
}

static int event(AirMain *row, const char *p, unsigned *active, unsigned *done)
{
    unsigned slot, j, k = 0;
    if ((*p != '+' && *p != '-') || p[1] < '0' || p[1] > '7')
        return 0;
    slot = (unsigned)(p[1]-'0');
    store_bits(row->x+AE_ACTIVE, *active, BUILD_SLOTS);
    store_bits(row->x+AE_DONE, *done, BUILD_SLOTS);
    for (j = 0; j < BUILD_SLOTS; ++j)
        k += (*active >> j) & 1;
    store_bits(row->x+AE_BUSY, (1u << k)-1, BUILD_SLOTS);
    if (*p == '+') {
        row->x[AE_START+slot].v = 1;
        *active |= 1u << slot;
    } else {
        row->x[AE_FINISH+slot].v = 1;
        *active &= ~(1u << slot);
        *done |= 1u << slot;
    }
    return 1;
}

AirError air_match_plan(const AirStatement *s, BuildGraph *g, AirFiles *index)
{
    ZkDigest shape, actual;
    if (air_index(g, index) || air_plan_hash(g, &actual) ||
        air_plan_hash(&s->graph, &shape) || memcmp(&shape, &actual, 32) ||
        g->keys != s->graph.keys)
        return AIR_WITNESS;
    return AIR_OK;
}

/* Row group 0 has the S9 blinders. The groups after it have the link
   blinders, four in each row. NULL is a free cell, which stays zero. */
static const ZkDigest *blinder(const AirWitness *w, const AirBlinders *links,
                               unsigned group, unsigned j)
{
    unsigned i;
    if (!group)
        return &w->blind[j];
    i = AIR_LINK_BLINDS*(group-1) + j;
    return i < links->count ? &links->blind[i] : NULL;
}

AirError air_trace_work(const AirCircuit *c, const AirWitness *w, AirMain *all,
                        AirTraceWork *work)
{
    return air_trace_session(c, w, NULL, all, work);
}

/* links is NULL only for a circuit with no tags. */
AirError air_trace_session(const AirCircuit *c, const AirWitness *w,
                           const AirBlinders *links, AirMain *all, AirTraceWork *work)
{
    BuildGraph g;
    AirFiles index;
    AirError e;
    uint64_t state[25] = {0};
    unsigned i, j, active = 0, done = 0, total = 0;
    if (!c || !w || !all || !work)
        return AIR_ARGUMENT;
    *work = (AirTraceWork){0};
    if (c->tags != (links ? links->count : 0))
        return AIR_PLAN;
    g = w->graph;
    if (air_match_plan(&c->public, &g, &index) ||
        !memchr(w->visits, 0, sizeof(w->visits)) ||
        strlen(w->visits) != 4*c->index.jobs)
        return AIR_WITNESS;
    memset(all, 0, c->shape.m*sizeof(*all));
    for (i = 0; i < c->shape.m; ++i) {
        const AirRow *r = &c->row[i];
        AirMain *row = all+i;
        switch (r->op) {
        case AIR_PAD:
            break;
        case AIR_RANDOM:
            for (j = 0; j < 4; ++j) {
                const ZkDigest *b = blinder(w, links, r->arg, j);
                if (b)
                    store_bytes(row->x+256*j, b->bytes, 32);
            }
            break;
        case AIR_ENTRY: {
            const AirEntry *entry = &w->cache[i-AIR_RECORD];
            store_bytes(row->x, entry->snapshot.bytes, 32);
            store_bytes(row->x+256, entry->binding.bytes, 32);
            row->x[512].v = entry->valid;
            break;
        }
        case AIR_INPUT:
            if (w->file[r->arg].n != 32)
                return AIR_FILE;
            store_bytes(row->x, w->file[r->arg].bytes, 32);
            hex_flags(row);
            break;
        case AIR_ABSORB:
            e = message(c, w, all, state, i, work);
            if (e)
                return e;
            break;
        case AIR_FILE_BLOCK: {
            const AirFile *f = &w->file[r->arg];
            unsigned char block[AIR_PORTS];
            if (f->n > AIR_FILE_MAX)
                return AIR_FILE;
            for (j = 0; j < AIR_PORTS; ++j) {
                block[j] = j < f->n ? f->bytes[j] : 6*(j == f->n);
                row->x[j].v = j >= f->n;
                ++work->file_cells;
            }
            block[135] |= 128;
            memset(state, 0, sizeof(state));
            absorb(row, state, block);
            break;
        }
        case AIR_ROUND:
            keccak_round(row, state, r->arg);
            ++work->rounds;
            break;
        case AIR_RESULT:
            state_bits(row, state);
            hex_flags(row);
            break;
        case AIR_DISTINCT: case AIR_COMPARE:
            e = comparison(c, all, i, &total, work);
            if (e)
                return e;
            break;
        case AIR_EVENT:
            if (!event(row, w->visits+2*r->arg, &active, &done))
                return AIR_WITNESS;
            break;
        }
    }
    return AIR_OK;
}

AirError air_trace(const AirCircuit *c, const AirWitness *w, AirMain *all)
{
    AirTraceWork work;
    return air_trace_work(c, w, all, &work);
}

/* One inversion per row. Never replace a vanishing denominator by zero. */
AirError air_lookup(const AirCircuit *c, const AirMain *rows, ZkE z,
                    AirLookup *lookup, AirFault *where)
{
    ZkE sum = {{0},{0}};
    unsigned i, j;
    for (i = 0; i < c->shape.m; ++i) {
        ZkFp ports[AIR_PORTS];
        AirFixed f;
        ZkE product = {{1},{0}}, reciprocal, den[AIR_PORTS];
        ZkE *y = lookup[i].y;
        air_fixed(c, i, &f);
        air_ports(&f, rows+i, ports);
        y[AIR_PORTS] = sum;
        for (j = 0; j < AIR_PORTS; ++j) {
            den[j] = z;
            den[j].a = zk_fsub(z.a, zk_fadd(f.v[AF_ID+j], ports[j]));
            if (!den[j].a.v && !den[j].b.v) {
                *where = (AirFault){i, j+1};
                return AIR_DENOMINATOR;
            }
            y[j] = product;
            product = zk_mul(product, den[j]);
        }
        if (!zk_einv(product, &reciprocal))
            return AIR_DENOMINATOR;
        for (j = AIR_PORTS; j; --j) {
            y[j-1] = zk_mul(y[j-1], reciprocal);
            reciprocal = zk_mul(reciprocal, den[j-1]);
            sum = zk_add(sum, zk_scale(y[j-1], f.v[AF_WEIGHT+j-1]));
        }
    }
    if (sum.a.v || sum.b.v) {
        *where = (AirFault){c->shape.m-1, AIR_LOOKUP};
        return AIR_BALANCE;
    }
    return AIR_OK;
}

AirError air_audit(const AirCircuit *c, const AirMain *rows, const AirLookup *lookup,
                   ZkE z, AirFault *where)
{
    unsigned i;
    for (i = 0; i < c->shape.m; ++i) {
        unsigned next = (i+1)%c->shape.m;
        AirFixed f;
        AirEval e;
        air_fixed(c, i, &f);
        e = air_eval(c, &f, rows+i, rows+next, lookup+i, lookup+next, z, NULL);
        if (e.failed) {
            *where = (AirFault){i, e.failed};
            return AIR_CONSTRAINT;
        }
    }
    return AIR_OK;
}
