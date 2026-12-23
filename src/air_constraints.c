/* Evaluate the same polynomial identities on the trace and off it.
   No branch on a trace value selects which identities to include. */
#include "air_internal.h"
#include <string.h>

const uint64_t air_iota[24] = {
    0x0000000000000001ULL, 0x0000000000008082ULL, 0x800000000000808aULL,
    0x8000000080008000ULL, 0x000000000000808bULL, 0x0000000080000001ULL,
    0x8000000080008081ULL, 0x8000000000008009ULL, 0x000000000000008aULL,
    0x0000000000000088ULL, 0x0000000080008009ULL, 0x000000008000000aULL,
    0x000000008000808bULL, 0x800000000000008bULL, 0x8000000000008089ULL,
    0x8000000000008003ULL, 0x8000000000008002ULL, 0x8000000000000080ULL,
    0x000000000000800aULL, 0x800000008000000aULL, 0x8000000080008081ULL,
    0x8000000000008080ULL, 0x0000000080000001ULL, 0x8000000080008008ULL
};

const unsigned air_rho[25] = {
     0,  1, 62, 28, 27, 36, 44,  6, 55, 20,  3, 10, 43,
    25, 39, 41, 45, 15, 21,  8, 18,  2, 61, 56, 14
};

typedef ZkFp F;
#define K(x) ((F){(x)})
#define ADD zk_fadd
#define SUB zk_fsub
#define MUL zk_fmul

void air_fixed(const AirCircuit *c, unsigned i, AirFixed *out)
{
    const AirRow *r = &c->row[i];
    F *f = out->v;
    unsigned j;
    memset(out, 0, sizeof(*out));
    f[r->op].v = 1;
    f[AF_FIRST_BLOCK].v = r->op == AIR_ABSORB && r->first;
    f[AF_TO_ROUND].v = r->op == AIR_ABSORB || r->op == AIR_FILE_BLOCK ||
                        (r->op == AIR_ROUND && r->arg < 23);
    f[AF_FIRST_LOOK].v = r->op == AIR_COMPARE && r->first;
    f[AF_MORE_LOOK].v = r->op == AIR_COMPARE && !r->last;
    f[AF_ELIGIBLE].v = r->eligible;
    f[AF_LAST_ELIGIBLE].v = r->eligible && r->last;
    f[AF_EXPECT_HIT].v = r->hit && r->last;
    f[AF_FIRST_EVENT].v = r->op == AIR_EVENT && r->first;
    f[AF_LAST_EVENT].v = r->op == AIR_EVENT && r->last;
    f[AF_ZERO].v = !i;
    if (r->op == AIR_ROUND)
        for (j = 0; j < 64; ++j)
            f[AF_RC+j].v = (air_iota[r->arg] >> j) & 1;
    for (j = 0; j < AIR_PORTS; ++j) {
        const AirPort *b = &r->port[j];
        f[AF_ID+j].v = 256u*b->id;
        f[AF_WEIGHT+j].v = b->weight < 0 ? ZK_PRIME-(unsigned)(-b->weight)
                                         : (unsigned)b->weight;
        f[AF_FIXED+j].v = b->fixed;
        f[AF_VALUE+j].v = b->value;
        f[AF_SECRET+j].v = b->secret;
    }
}

static F pack_bits(const F *v, unsigned n)
{
    F t = K(0);
    while (n)
        t = ADD(ADD(t,t), v[--n]);
    return t;
}

void air_ports(const AirFixed *fixed, const AirMain *row, F *port)
{
    const F *f = fixed->v, *a = row->x, *v = a+AIR_V;
    F data = ADD(ADD(f[AIR_RANDOM], f[AIR_ENTRY]), ADD(f[AIR_COMPARE],f[AIR_DISTINCT]));
    F block = ADD(f[AIR_ABSORB], f[AIR_FILE_BLOCK]);
    F hashed = ADD(f[AIR_INPUT], f[AIR_RESULT]);
    unsigned j;
    for (j = 0; j < AIR_PORTS; ++j) {
        F raw = pack_bits(a+8*j, 8);
        F r = ADD(MUL(data, raw), MUL(block, pack_bits(v+8*j, 8)));
        if (j < 32)
            r = ADD(r, MUL(hashed, raw));
        else if (j < 96) {
            unsigned k = j-32;
            F digit = pack_bits(a+4*(k^1), 4);
            F ascii = ADD(ADD(K(48), digit), MUL(K(39), v[k]));
            r = ADD(r, MUL(hashed, ascii));
        }
        port[j] = r;
    }
}

typedef struct {
    AirEval result;
    const ZkE *powers;
} Checks;

static void check_f(Checks *b, F v)
{
    unsigned n = b->result.count++;
    if (n >= AIR_IDENTITIES) {
        b->result.failed = n+1;
        return;
    }
    if (b->powers)
        b->result.value = zk_add(b->result.value, zk_scale(b->powers[n], v));
    else if (v.v && !b->result.failed)
        b->result.failed = n+1;
}

static void check_e(Checks *b, ZkE v)
{
    unsigned n = b->result.count++;
    if (n >= AIR_IDENTITIES) {
        b->result.failed = n+1;
        return;
    }
    if (b->powers)
        b->result.value = zk_add(b->result.value, zk_mul(b->powers[n], v));
    else if ((v.a.v || v.b.v) && !b->result.failed)
        b->result.failed = n+1;
}

static F bit_xor(F a, F b)
{
    F ab = MUL(a, b);
    return SUB(ADD(a,b), ADD(ab,ab));
}

static F sum_bits(const F *x, unsigned n)
{
    F v = K(0);
    while (n)
        v = ADD(v, x[--n]);
    return v;
}

static void inactive(Checks *b, const F *f, const F *a)
{
    unsigned j;
    const F *v = a+AIR_V;
    F cmp = ADD(f[AIR_DISTINCT], f[AIR_COMPARE]);
    F hex = ADD(f[AIR_RESULT], f[AIR_INPUT]);
    check_f(b, SUB(sum_bits(f, AIR_EVENT+1), K(1)));
    for (j = 0; j < AIR_J; ++j)
        check_f(b, MUL(a[j], SUB(a[j], K(1))));
    /* Sums of checked bits in these ranges are smaller than p. */
    check_f(b, MUL(ADD(f[AIR_PAD], f[AF_FIRST_BLOCK]), sum_bits(a, AIR_V)));
    check_f(b, MUL(f[AIR_RANDOM], sum_bits(a+1024, AIR_V-1024)));
    check_f(b, MUL(f[AIR_ENTRY], sum_bits(a+513, AIR_V-513)));
    check_f(b, MUL(f[AIR_INPUT], sum_bits(a+256, AIR_V-256)));
    check_f(b, MUL(f[AIR_FILE_BLOCK], sum_bits(a+136, AIR_V-136)));
    check_f(b, MUL(f[AIR_EVENT], sum_bits(a+40, AIR_V-40)));
    check_f(b, MUL(cmp, ADD(sum_bits(a+1025, 7), sum_bits(a+1033, AIR_V-1033))));
    check_f(b, MUL(f[AIR_COMPARE], a[1032]));
    check_f(b, MUL(ADD(ADD(f[AIR_PAD], f[AIR_RANDOM]), ADD(f[AIR_ENTRY], f[AIR_EVENT])),
                   sum_bits(v, 1088)));
    check_f(b, MUL(f[AIR_ROUND], sum_bits(v+640, 448)));
    check_f(b, MUL(hex, sum_bits(v+64, 1024)));
    check_f(b, MUL(cmp, sum_bits(v+16, 1072)));
    for (j = 0; j < AIR_PORTS; ++j) {
        F active = f[AF_SECRET+j];
        if (j < 8)
            active = ADD(active, cmp);
        check_f(b, MUL(SUB(K(1), active), a[AIR_J+j]));
    }
    check_f(b, MUL(SUB(K(1), f[AIR_COMPARE]), a[AIR_COUNT]));
}

static void bytes_and_flags(Checks *b, const F *f, const F *a, const F *port)
{
    const F *v = a+AIR_V;
    F hex = ADD(f[AIR_INPUT], f[AIR_RESULT]);
    F file = f[AIR_FILE_BLOCK];
    unsigned i;
    for (i = 0; i < 64; ++i) {
        const F *d = a+4*(i^1);
        F alpha = MUL(d[3], SUB(ADD(d[1], d[2]), MUL(d[1], d[2])));
        check_f(b, MUL(hex, SUB(v[i], alpha)));
    }
    check_f(b, MUL(file, SUB(a[135], K(1))));
    for (i = 0; i < AIR_PORTS; ++i) {
        F prev = i ? a[i-1] : K(0), secret = f[AF_SECRET+i];
        F data = pack_bits(v+8*i, 8);
        F unpad = i == 135 ? SUB(data, K(128)) : data;
        F lo = MUL(SUB(K(1), v[8*i+5]), SUB(K(1), v[8*i+6]));
        check_f(b, MUL(file, MUL(prev, SUB(K(1), a[i]))));
        check_f(b, MUL(file, SUB(MUL(a[i], unpad), MUL(K(6), SUB(a[i], prev)))));
        check_f(b, MUL(secret, v[8*i+7]));
        check_f(b, MUL(secret, lo));
        check_f(b, MUL(secret, SUB(MUL(SUB(K(127), data), a[AIR_J+i]), K(1))));
        check_f(b, SUB(MUL(f[AF_FIXED+i], port[i]), f[AF_VALUE+i]));
    }
}

static void permutation(Checks *b, const F *f, const F *a, const F *next)
{
    unsigned x, y, z;
    F rotated[1600];
    const F *v = a+AIR_V, *nv = next+AIR_V;
    F round = f[AIR_ROUND], absorb = f[AIR_ABSORB], file = f[AIR_FILE_BLOCK];
    F straight = SUB(ADD(ADD(round, absorb), file), f[AF_TO_ROUND]);
    for (x = 0; x < 5; ++x) {
        for (z = 0; z < 64; ++z) {
            unsigned j = 64*x+z;
            F left = v[64*((x+4)%5)+z];
            F right = v[64*((x+1)%5)+(z+63)%64];
            F post = bit_xor(v[j], bit_xor(left, right));
            F t = SUB(K(0), v[j+320]);
            check_f(b, MUL(round, SUB(v[j+320], post)));
            for (y = 0; y < 5; ++y) {
                unsigned lane = x+5*y;
                unsigned dst = y+5*((2*x+3*y)%5);
                F bit = a[64*lane+z];
                rotated[64*dst+(z+air_rho[lane])%64] = bit;
                t = ADD(t, bit);
            }
            check_f(b, MUL(round, MUL(t, MUL(SUB(t,K(2)), SUB(t,K(4))))));
        }
    }
    for (y = 0; y < 5; ++y) {
        for (x = 0; x < 5; ++x) {
            for (z = 0; z < 64; ++z) {
                unsigned i = 64*(5*y+x)+z, j = 64*x+z;
                F u = rotated[64*(5*y+(x+1)%5)+z];
                F w = rotated[64*(5*y+(x+2)%5)+z];
                F chi = bit_xor(rotated[i], MUL(SUB(K(1),u), w));
                F out = MUL(round, chi);
                F block = i < 1088 ? v[i] : K(0);
                F init = bit_xor(next[i], bit_xor(nv[j], nv[j+320]));
                F target = ADD(MUL(f[AF_TO_ROUND], init), MUL(straight, next[i]));
                if (i < 64)
                    out = ADD(out, MUL(f[AF_RC+z], SUB(K(1), ADD(chi,chi))));
                out = ADD(out, ADD(MUL(absorb, bit_xor(a[i],block)), MUL(file, block)));
                check_f(b, SUB(target, out));
            }
        }
    }
}

static void cache(Checks *b, const F *f, const F *a, const F *next)
{
    unsigned j;
    const F *v = a+AIR_V;
    F cmp = ADD(f[AIR_COMPARE], f[AIR_DISTINCT]);
    F total = ADD(a[AIR_COUNT], v[15]);
    check_f(b, MUL(f[AIR_ENTRY], MUL(SUB(K(1), a[512]), sum_bits(a, 512))));
    for (j = 0; j < 8; ++j) {
        F eq = v[j], inv = a[AIR_J+j];
        F previous = j ? v[7+j] : a[1024];
        F delta = SUB(pack_bits(a+32*j, 32), pack_bits(a+512+32*j, 32));
        F diff = SUB(pack_bits(a+256+32*j, 32), pack_bits(a+768+32*j, 32));
        check_f(b, MUL(cmp, MUL(eq, delta)));
        check_f(b, MUL(cmp, SUB(MUL(inv, delta), SUB(K(1), eq))));
        check_f(b, MUL(cmp, MUL(eq, inv)));
        check_f(b, MUL(cmp, SUB(v[8+j], MUL(previous, eq))));
        check_f(b, MUL(f[AF_ELIGIBLE], MUL(v[15], diff)));
    }
    check_f(b, MUL(f[AIR_DISTINCT], MUL(a[1032], v[15])));
    check_f(b, MUL(f[AF_FIRST_LOOK], a[AIR_COUNT]));
    check_f(b, MUL(f[AF_MORE_LOOK], SUB(total, next[AIR_COUNT])));
    check_f(b, SUB(MUL(f[AF_LAST_ELIGIBLE], total), f[AF_EXPECT_HIT]));
}

static void schedule(Checks *b, const BuildGraph *g, const F *f, const F *a, const F *next)
{
    F event = f[AIR_EVENT], first = f[AF_FIRST_EVENT], last = f[AF_LAST_EVENT];
    F step = SUB(event, last);
    unsigned i, j;
    check_f(b, MUL(event, SUB(sum_bits(a, 16), K(1))));
    check_f(b, MUL(first, sum_bits(a+AE_ACTIVE, 16)));
    check_f(b, MUL(event, SUB(sum_bits(a+AE_ACTIVE, 8), sum_bits(a+AE_BUSY, 8))));
    check_f(b, MUL(event, sum_bits(a+AE_BUSY+g->workers, 8-g->workers)));
    for (i = 0; i < BUILD_SLOTS; ++i) {
        F start = a[AE_START+i], end = a[AE_FINISH+i], busy = a[AE_BUSY+i];
        F active = a[AE_ACTIVE+i], done = a[AE_DONE+i];
        F active_after = SUB(ADD(active, start), end), done_after = ADD(done, end);
        F required = K((g->keys >> i) & 1);
        F pending = K(0);
        for (j = 0; j < BUILD_SLOTS; ++j)
            if (i < g->count && (g->needs[i] & (1u << j)))
                pending = ADD(pending, SUB(K(1), a[AE_DONE+j]));
        if (i)
            check_f(b, MUL(event, MUL(busy, SUB(K(1), a[AE_BUSY+i-1]))));
        check_f(b, MUL(event, MUL(SUB(K(1), required), ADD(start, end))));
        check_f(b, MUL(event, MUL(start, ADD(done, active))));
        check_f(b, MUL(event, MUL(start, pending)));
        check_f(b, MUL(event, MUL(end, SUB(K(1), active))));
        check_f(b, MUL(step, SUB(next[AE_ACTIVE+i], active_after)));
        check_f(b, MUL(step, SUB(next[AE_DONE+i], done_after)));
        check_f(b, MUL(last, active_after));
        check_f(b, MUL(last, SUB(done_after, required)));
    }
}

static void balances(Checks *b, const F *f, const F *port, const ZkE *y,
                     const ZkE *next, ZkE z)
{
    ZkE total = y[AIR_PORTS], one = {{1},{0}};
    unsigned i;
    check_e(b, zk_scale(total, f[AF_ZERO]));
    for (i = 0; i < AIR_PORTS; ++i) {
        ZkE d = z;
        d.a = SUB(d.a, ADD(f[AF_ID+i], port[i]));
        check_e(b, zk_sub(zk_mul(d, y[i]), one));
        total = zk_add(total, zk_scale(y[i], f[AF_WEIGHT+i]));
    }
    check_e(b, zk_sub(total, next[AIR_PORTS]));
}

AirEval air_eval(const AirCircuit *c, const AirFixed *fixed,
                 const AirMain *row, const AirMain *next, const AirLookup *lookup,
                 const AirLookup *following, ZkE z, const ZkE *powers)
{
    F port[AIR_PORTS];
    Checks b = {0};
    b.powers = powers;
    air_ports(fixed, row, port);
    inactive(&b, fixed->v, row->x);
    bytes_and_flags(&b, fixed->v, row->x, port);
    permutation(&b, fixed->v, row->x, next->x);
    cache(&b, fixed->v, row->x, next->x);
    schedule(&b, &c->public.graph, fixed->v, row->x, next->x);
    balances(&b, fixed->v, port, lookup->y, following->y, z);
    return b.result;
}
