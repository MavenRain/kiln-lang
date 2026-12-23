/* Goldilocks and its quadratic extension. All arithmetic is unsigned. */
#include "proof_internal.h"
#include <limits.h>

typedef char ZkWidths[(CHAR_BIT == 8 && UINT_MAX >= UINT32_MAX &&
                       sizeof(ZkFp) == 8 && sizeof(ZkE) == 16) ? 1 : -1];

ZkFp zk_fadd(ZkFp a, ZkFp b)
{
    uint64_t gap = ZK_PRIME - b.v;
    return (ZkFp){a.v >= gap ? a.v - gap : a.v + b.v};
}

ZkFp zk_fsub(ZkFp a, ZkFp b)
{
    return (ZkFp){a.v >= b.v ? a.v - b.v : ZK_PRIME - (b.v - a.v)};
}

ZkFp zk_fmul(ZkFp a, ZkFp b)
{
    uint64_t x = (uint32_t)a.v, y = (uint32_t)b.v;
    uint64_t h = a.v >> 32, k = b.v >> 32;
    uint64_t lo = x*y, mid = h*y + (lo >> 32);
    uint64_t carry = x*k + (uint32_t)mid;
    uint64_t high = h*k + (mid >> 32) + (carry >> 32);
    uint64_t low = (carry << 32) | (uint32_t)lo;
    /* Each partial product plus one limb fits. Split the high word
       at 32 bits. In K, 2^64 = 2^32 - 1 and 2^96 = -1. */
    ZkFp a0 = {low >= ZK_PRIME ? low - ZK_PRIME : low};
    ZkFp a1 = {(uint64_t)(uint32_t)high * UINT32_MAX};
    return zk_fsub(zk_fadd(a0, a1), (ZkFp){high >> 32});
}

ZkFp zk_pow(ZkFp a, uint64_t n)
{
    ZkFp out = {1};
    while (n) {
        if (n & 1)
            out = zk_fmul(out, a);
        a = zk_fmul(a, a);
        n >>= 1;
    }
    return out;
}

int zk_inv(ZkFp a, ZkFp *inverse)
{
    if (!a.v || a.v >= ZK_PRIME)
        return 0;
    *inverse = zk_pow(a, ZK_PRIME-2);
    return 1;
}

ZkE zk_add(ZkE a, ZkE b)
{
    return (ZkE){zk_fadd(a.a,b.a), zk_fadd(a.b,b.b)};
}

ZkE zk_sub(ZkE a, ZkE b)
{
    return (ZkE){zk_fsub(a.a,b.a), zk_fsub(a.b,b.b)};
}

ZkE zk_scale(ZkE a, ZkFp k)
{
    return (ZkE){zk_fmul(a.a,k), zk_fmul(a.b,k)};
}

ZkE zk_mul(ZkE a, ZkE b)
{
    ZkFp real = zk_fadd(zk_fmul(a.a,b.a), zk_fmul((ZkFp){7},zk_fmul(a.b,b.b)));
    ZkFp imag = zk_fadd(zk_fmul(a.a,b.b), zk_fmul(a.b,b.a));
    return (ZkE){real, imag};
}

int zk_einv(ZkE a, ZkE *inverse)
{
    ZkFp norm, reciprocal;
    if (a.a.v >= ZK_PRIME || a.b.v >= ZK_PRIME)
        return 0;
    norm = zk_fsub(zk_fmul(a.a,a.a), zk_fmul((ZkFp){7},zk_fmul(a.b,a.b)));
    if (!zk_inv(norm, &reciprocal))
        return 0;
    a.b = zk_fsub((ZkFp){0},a.b);
    *inverse = zk_scale(a,reciprocal);
    return 1;
}

int zk_equal(ZkE a, ZkE b)
{
    return a.a.v == b.a.v && a.b.v == b.b.v;
}

void zk_word(unsigned char *p, uint32_t n)
{
    unsigned i;
    for (i = 0; i < 4; ++i)
        p[i] = (unsigned char)(n >> (8*i));
}

uint32_t zk_read(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

void zk_encode_f(unsigned char *p, ZkFp a)
{
    zk_word(p, (uint32_t)a.v);
    zk_word(p+4, (uint32_t)(a.v >> 32));
}

void zk_encode_e(unsigned char *p, ZkE a)
{
    zk_encode_f(p, a.a);
    zk_encode_f(p+8, a.b);
}

int zk_decode_f(const unsigned char *p, ZkFp *a)
{
    uint64_t n = zk_read(p) | (uint64_t)zk_read(p+4) << 32;
    if (n >= ZK_PRIME)
        return 0;
    a->v = n;
    return 1;
}

int zk_decode_e(const unsigned char *p, ZkE *a)
{
    ZkE temp;
    if (!zk_decode_f(p,&temp.a) || !zk_decode_f(p+8,&temp.b))
        return 0;
    *a = temp;
    return 1;
}

int zk_size(size_t base, size_t count, size_t unit, size_t cap, ZkLength *size)
{
    if (!unit || base > cap || count > (cap-base)/unit)
        return 0;
    size->n = base + count*unit;
    return 1;
}

int zk_domain(ZkRows rows, ZkShape *out)
{
    ZkShape z;
    unsigned m = rows.n, r = 0, d;
    size_t unit;
    if (m < ZK_ROWS_MIN || m > ZK_ROWS_MAX || (m & (m-1)))
        return 0;
    z.rows = rows;
    z.degree.n = 2*m;
    z.points.n = 16*m;
    for (d = z.degree.n; d > 1; d >>= 1)
        ++r;
    z.rounds.n = r;
    z.queries.n = m/2 < 192 ? m/2 : 192;
    /* r <= 11. Query sizes are at most 3976 before multiplication. */
    unit = 16 + 104*r + 16*r*(r+5);
    if (!zk_size(116+32*r,z.queries.n,unit,ZK_PROOF_CAP,&z.proof) ||
        !zk_size(0,5*m+z.points.n-8,64,ZK_RANDOM_CAP,&z.entropy))
        return 0;
    *out = z;
    return 1;
}

static int supported(const ZkShape *s)
{
    ZkShape z;
    return zk_domain(s->rows,&z) && z.points.n == s->points.n &&
           z.degree.n == s->degree.n && z.rounds.n == s->rounds.n &&
           z.queries.n == s->queries.n && z.proof.n == s->proof.n &&
           z.entropy.n == s->entropy.n;
}

int zk_point(const ZkShape *s, ZkRound round, ZkIndex index, ZkFp *out)
{
    unsigned j = round.n;
    uint64_t step;
    if (!supported(s) || j >= s->rounds.n || index.n >= (s->points.n >> j))
        return 0;
    /* 2^j * i < N. The exponent is strictly below p. */
    step = (ZK_PRIME - 1) / s->points.n;
    *out = zk_pow((ZkFp){7}, (1 + step * index.n) << j);
    return 1;
}

int zk_transform(const ZkShape *s, ZkE *a, ZkPoints capacity)
{
    unsigned i, j, n, width;
    ZkFp shift = {1}, g = {7};
    if (!supported(s) || capacity.n != s->points.n)
        return 0;
    n = capacity.n;
    for (i = 0; i < s->degree.n; ++i)
        if (a[i].a.v >= ZK_PRIME || a[i].b.v >= ZK_PRIME)
            return 0;
    /* Evaluate at 7 times the subgroup. Scale coefficient i by 7^i. */
    for (i = 0; i < s->degree.n; ++i) {
        a[i] = zk_scale(a[i],shift);
        shift = zk_fmul(shift,g);
    }
    for (; i < n; ++i)
        a[i] = (ZkE){{0},{0}};
    for (i = 1, j = 0; i < n; ++i) {
        unsigned bit = n >> 1;
        while (j & bit) {
            j ^= bit;
            bit >>= 1;
        }
        j ^= bit;
        if (j > i) {
            ZkE temp = a[i];
            a[i] = a[j];
            a[j] = temp;
        }
    }
    for (width = 2; width <= n; width *= 2) {
        unsigned half = width/2;
        ZkFp step = zk_pow(g, (ZK_PRIME-1)/width);
        for (i = 0; i < n; i += width) {
            ZkFp w = {1};
            for (j = i; j < i+half; ++j) {
                ZkE even = a[j], odd = zk_scale(a[j+half],w);
                a[j] = zk_add(even,odd);
                a[j+half] = zk_sub(even,odd);
                w = zk_fmul(w,step);
            }
        }
    }
    return 1;
}
