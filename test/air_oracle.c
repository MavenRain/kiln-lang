/* A finite check of the ideal query experiment in docs/AIR.md.
   These are deterministic polynomials. There is no hash transcript. */
#include "../src/air_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "air oracle %u: %s\n", __LINE__, #c); exit(1); \
} } while (0)

enum { M = 256, D = 512, N = 4096, PAIRS = 64, BOTH = 128 };
typedef struct { ZkE a[D]; } Polynomial;
typedef struct {
    Polynomial base[2], trace[2], raw[6], part[6], mask;
} View;
static View view[2];
static Polynomial full;
static ZkFp point[M], t[M];
static unsigned position[PAIRS];

static ZkE at(const Polynomial *f, ZkFp x)
{
    unsigned i = D;
    ZkE y = {{0},{0}};
    while (i)
        y = zk_add(zk_scale(y,x), f->a[--i]);
    return y;
}

/* Fit the next value by adding a multiple of the product of the
   previous linear factors. Keep the polynomial in coefficient form. */
static void interpolate(Polynomial *out, const ZkE *value, unsigned n)
{
    ZkFp basis[M+1] = {{1}};
    unsigned i, j;
    memset(out, 0, sizeof(*out));
    for (i = 0; i < n; ++i) {
        ZkFp b = {0}, inv;
        ZkE a;
        for (j = i+1; j; --j)
            b = zk_fadd(zk_fmul(b,point[i]),basis[j-1]);
        CHECK(zk_inv(b, &inv));
        a = zk_scale(zk_sub(value[i],at(out,point[i])),inv);
        for (j = 0; j <= i; ++j)
            out->a[j] = zk_add(out->a[j],zk_scale(a,basis[j]));
        for (j = i+1; j; --j)
            basis[j] = zk_fsub(basis[j-1],zk_fmul(point[i],basis[j]));
        basis[0] = zk_fsub((ZkFp){0},zk_fmul(point[i],basis[0]));
        CHECK(zk_equal(at(out,point[i]),value[i]));
    }
}

static void fill(Polynomial *f, unsigned seed, int extension)
{
    unsigned i;
    for (i = 0; i < M; ++i) {
        f->a[i].a.v = seed+3*i+i*i;
        f->a[i].b.v = extension ? seed*17+13*i : 0;
    }
}

static void traces(unsigned column)
{
    Polynomial b[2] = {0};
    ZkE value[M];
    unsigned i, j;
    fill(&b[0], 7+column, column);
    fill(view[0].base+column, 3+column, column);
    fill(view[1].base+column, 8+column, column);
    for (i = 0; i < M; ++i) {
        ZkFp inv;
        ZkE delta = zk_sub(at(view[0].base+column,point[i]),at(view[1].base+column,point[i]));
        CHECK(zk_inv(zk_fsub(t[i],(ZkFp){1}), &inv));
        value[i] = zk_add(at(&b[0],point[i]),zk_scale(delta,inv));
    }
    interpolate(&b[1],value,M);
    for (j = 0; j < 2; ++j)
        for (i = 0; i < M; ++i) {
            Polynomial *w = view[j].trace+column;
            w->a[i] = zk_sub(view[j].base[column].a[i], b[j].a[i]);
            w->a[M+i] = b[j].a[i];
            CHECK(column || (!w->a[i].b.v && !w->a[M+i].b.v));
        }
}

static ZkE total(Polynomial *p, ZkFp x)
{
    unsigned j = 6;
    ZkFp m = zk_pow(x, M);
    ZkE sum = {{0},{0}};
    while (j)
        sum = zk_add(at(p+--j,x), zk_scale(sum,m));
    return sum;
}

static void parts(void)
{
    static Polynomial a[2][5];
    ZkE value[BOTH], delta[BOTH] = {0};
    unsigned i, j, k;
    for (j = 0; j < 6; ++j) {
        fill(view[0].raw+j,21+j,1);
        if (j)
            fill(view[1].raw+j,30+j,1);
    }
    /* Fix one weighted sum at each unshifted point. */
    for (i = 0; i < BOTH; ++i)
        value[i] = zk_sub(total(view[0].raw,point[i]),total(view[1].raw,point[i]));
    interpolate(view[1].raw,value,BOTH);
    for (j = 0; j < 5; ++j) {
        fill(a[0]+j,53+j,1);
        for (i = 0; i < BOTH; ++i) {
            ZkFp inv;
            ZkE diff = zk_sub(at(view[0].raw+j,point[i]), at(view[1].raw+j,point[i]));
            CHECK(zk_inv(t[i], &inv));
            delta[i] = zk_scale(zk_add(diff,delta[i]),inv);
            value[i] = zk_add(at(a[0]+j,point[i]),delta[i]);
        }
        interpolate(a[1]+j,value,BOTH);
    }
    for (k = 0; k < 2; ++k) {
        View *v = &view[k];
        for (j = 0; j < 6; ++j) {
            v->part[j] = v->raw[j];
            for (i = 0; i < M; ++i) {
                if (j)
                    v->part[j].a[i] = zk_sub(v->part[j].a[i], a[k][j-1].a[i]);
                if (j < 5)
                    v->part[j].a[i+M] = a[k][j].a[i];
            }
        }
        for (i = 0; i < M; ++i)
            CHECK(zk_equal(total(v->raw,point[i]),total(v->part,point[i])));
    }
}

static void couple(void)
{
    unsigned i, j, k;
    ZkE lambda = {{3},{5}};
    traces(0);
    traces(1);
    parts();
    for (i = 0; i < D; ++i)
        full.a[i] = (ZkE){{51+i*i},{19+2*i}};
    for (k = 0; k < 2; ++k) {
        View *v = &view[k];
        ZkE power = lambda;
        v->mask = full;
        /* Vary one base column, one lookup column and six parts.
           All other columns can be held common. */
        for (j = 0; j < AIR_BATCH; ++j) {
            Polynomial *f = j == 0 ? v->trace : j == AIR_MAIN ? v->trace+1 :
                            j >= AIR_MAIN+AIR_LOOKUP ? v->part+(j-AIR_MAIN-AIR_LOOKUP) : NULL;
            if (f)
                for (i = 0; i < D; ++i)
                    v->mask.a[i] = zk_sub(v->mask.a[i],zk_mul(power,f->a[i]));
            power = zk_mul(power,lambda);
        }
        for (i = 0; i < BOTH; ++i) {
            AirMain x = {0};
            AirLookup y = {0};
            AirParts q;
            ZkE power_list[AIR_BATCH+1];
            x.x[0] = at(v->trace,point[i]).a;
            y.y[0] = at(v->trace+1,point[i]);
            for (j = 0; j < AIR_PARTS; ++j)
                q.q[j] = at(v->part+j,point[i]);
            q.q[6] = at(&v->mask,point[i]);
            air_powers(power_list,lambda,AIR_BATCH+1);
            CHECK(zk_equal(air_batch(&x,&y,&q,power_list),at(&full,point[i])));
        }
    }
}

static void fold_check(void)
{
    Polynomial current = full;
    unsigned round, n = N, degree = D;
    for (round = 0; round < 9; ++round) {
        Polynomial next = {0};
        ZkE coin = {{2+round},{17+round}};
        unsigned i;
        for (i = 0; i < degree/2; ++i)
            next.a[i] = zk_add(current.a[2*i],zk_mul(coin,current.a[2*i+1]));
        for (i = 0; i < PAIRS; ++i) {
            ZkFp x = air_point(N,round,position[i]%(n/2));
            ZkE sum = zk_fold(at(&current,x), at(&current,zk_fsub((ZkFp){0},x)), x, coin);
            CHECK(zk_equal(sum,at(&next,zk_fmul(x,x))));
        }
        current = next;
        n /= 2;
        degree /= 2;
    }
    CHECK(n == 8 && degree == 1);
}

int main(void)
{
    unsigned i, j;
    ZkFp rotate = zk_pow((ZkFp){7}, (ZK_PRIME-1)/M), h = {1};
    for (i = 0; i < PAIRS; ++i) {
        position[i] = 32*i+i%16;
        for (j = 0; j < 2; ++j) {
            unsigned k = 2*i+j;
            point[k] = air_point(N, 0, position[i]+j*(N/2));
            point[BOTH+k] = zk_fmul(point[k], rotate);
            CHECK(point[BOTH+k].v == air_point(N, 0, position[i]+j*(N/2)+16).v);
        }
    }
    for (i = 0; i < M; ++i) {
        t[i] = zk_pow(point[i], M);
        CHECK(t[i].v != 0 && t[i].v != 1);
        for (j = 0; j < i; ++j)
            CHECK(point[i].v != point[j].v);
    }
    couple();
    for (i = 0; i < M; ++i) {
        for (j = 0; j < 2; ++j) {
            unsigned k;
            CHECK(zk_equal(at(view[0].trace+j, point[i]), at(view[1].trace+j, point[i])));
            for (k = 0; k < 2; ++k)
                CHECK(zk_equal(at(view[k].base+j,h), at(view[k].trace+j,h)));
        }
        if (i < BOTH) {
            for (j = 0; j < 6; ++j)
                CHECK(zk_equal(at(view[0].part+j,point[i]), at(view[1].part+j,point[i])));
            CHECK(zk_equal(at(&view[0].mask,point[i]), at(&view[1].mask,point[i])));
        }
        h = zk_fmul(h,rotate);
    }
    CHECK(!zk_equal(view[0].base[0].a[0],view[1].base[0].a[0]));
    CHECK(!zk_equal(view[0].base[1].a[0],view[1].base[1].a[0]));
    CHECK(!zk_equal(view[0].raw[0].a[0],view[1].raw[0].a[0]));
    CHECK(!zk_equal(view[0].mask.a[0],view[1].mask.a[0]));
    fold_check();
    puts("s9 ideal oracle: ok (256 signed and rotated points, 128 tuples of six parts and R, 576 folds)");
    return 0;
}
