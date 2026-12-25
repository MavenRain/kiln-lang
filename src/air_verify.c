/* Public verification. The base row, the neighbour and both signs
   are authenticated under the same fixed commitments. */
#include "air_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    AirCircuit c;
    AirChallenges challenge;
    ZkE weights[AIR_IDENTITIES], batch[AIR_BATCH+1];
    AirMain x[4];
    AirLookup y[4];
    AirParts parts[2];
    ZkFp domain[AIR_ROWS_MAX], before[AIR_ROWS_MAX];
    const unsigned char *p;
    size_t left;
} Verifier;

static const unsigned char *take(Verifier *v, size_t n)
{
    const unsigned char *start = v->p;
    if (n > v->left)
        return NULL;
    v->p += n;
    v->left -= n;
    return start;
}

/* session is NULL for an S9 proof. Then claim is the digest of the statement. */
static AirError public_coins(Verifier *v, ZkDigest claim, const AirSessionDigest *session)
{
    const AirShape *s = &v->c.shape;
    AirChallenges *k = &v->challenge;
    AirTranscript t;
    unsigned char header[32];
    const unsigned char *p = take(v, sizeof(header));
    unsigned i;
    if (session)
        air_session_header(header, s);
    else
        air_header(header, s);
    if (!p || memcmp(header, p, sizeof(header)))
        return AIR_HEADER;
    if (session)
        air_session_begin(s, header, session, &k->root[0], &t);
    else
        t = air_begin(s, header, claim, k->root[0]);
    if (!air_coin(&t, AIR_POLE, 0, &k->pole))
        return AIR_COIN;
    for (i = 1; i <= s->rounds+1; ++i) {
        p = take(v, 32);
        if (!p)
            return AIR_LENGTH;
        memcpy(k->root[i].bytes, p, 32);
        air_bind(&t, i, k->root[i]);
        if (i == 1 && !air_coin(&t, AIR_ALPHA, 0, &k->alpha))
            return AIR_COIN;
        if (i == 2 && !air_coin(&t, AIR_LAMBDA, 0, &k->lambda))
            return AIR_COIN;
        if (i >= 2 && !air_coin(&t, AIR_ROUND_COIN, i-2, &k->fold[i-2]))
            return AIR_COIN;
    }
    p = take(v, 16);
    if (!p)
        return AIR_LENGTH;
    if (!zk_decode_e(p, &k->constant))
        return AIR_RESIDUE;
    k->seal = air_seal(&t, k->constant);
    return AIR_OK;
}

static int residues(unsigned tree, const unsigned char *p, void *values)
{
    unsigned i;
    if (tree == 0) {
        AirMain *r = values;
        for (i = 0; i < AIR_MAIN; ++i)
            if (!zk_decode_f(p+8*i, r->x+i))
                return 0;
    } else {
        ZkE *x = tree == 1 ? ((AirLookup *)values)->y :
                 tree == 2 ? ((AirParts *)values)->q : (ZkE *)values;
        for (i = 0; i < air_width(tree)/16; ++i)
            if (!zk_decode_e(p+16*i, x+i))
                return 0;
    }
    return 1;
}

static AirError opening(Verifier *v, unsigned tree, unsigned pos, void *values)
{
    const AirShape *s = &v->c.shape;
    unsigned h = s->h - (tree <= 2 ? 0 : tree-2);
    unsigned size = air_width(tree), i;
    const unsigned char *p = take(v, 64+size+32*h);
    ZkSalt salt;
    ZkDigest d;
    if (!p || pos >= (1u << h))
        return AIR_LENGTH;
    memcpy(salt.bytes, p, 64);
    if (!residues(tree, p+64, values))
        return AIR_RESIDUE;
    d = air_leaf(s->n, tree, pos, &salt, p+64, size);
    p += 64+size;
    for (i = 1; i <= h; ++i) {
        ZkDigest other;
        memcpy(other.bytes, p, 32);
        p += 32;
        d = (pos & 1) ? air_parent(s->n, tree, pos/2, i, other, d)
                      : air_parent(s->n, tree, pos/2, i, d, other);
        pos /= 2;
    }
    return memcmp(&d, &v->challenge.root[tree], 32) ? AIR_PATH : AIR_OK;
}

/* At x the coefficient of public row z is
   z*(x^m-1)/(m*(x-z)). Invert all the denominators together. */
static int interpolate(Verifier *v, ZkFp x, ZkFp vanish, AirFixed *out)
{
    unsigned m = v->c.shape.m, i;
    ZkFp product = {1}, inverse;
    for (i = 0; i < m; ++i) {
        v->before[i] = product;
        product = zk_fmul(product, zk_fsub(x, v->domain[i]));
    }
    if (!zk_inv(zk_fmul(product, (ZkFp){m}), &inverse))
        return 0;
    inverse = zk_fmul(inverse, vanish);
    memset(out, 0, sizeof(*out));
    for (i = m; i > 0; --i) {
        unsigned j;
        ZkFp z = v->domain[i-1];
        ZkFp scale = zk_fmul(zk_fmul(inverse, v->before[i-1]), z);
        AirFixed f;
        air_fixed(&v->c, i-1, &f);
        for (j = 0; j < AIR_FIXED; ++j)
            if (f.v[j].v)
                out->v[j] = zk_fadd(out->v[j], zk_fmul(scale, f.v[j]));
        inverse = zk_fmul(inverse, zk_fsub(x, z));
    }
    return 1;
}

static AirError check_quotient(Verifier *v, unsigned side, ZkFp x, ZkE *word)
{
    AirFixed fixed;
    AirEval e;
    ZkFp t = zk_pow(x, v->c.shape.m), vanish = zk_fsub(t, (ZkFp){1});
    const ZkE *q = v->parts[side].q;
    ZkE sum = {{0},{0}};
    unsigned j;
    if (!vanish.v || !interpolate(v, x, vanish, &fixed))
        return AIR_DENOMINATOR;
    e = air_eval(&v->c, &fixed, v->x+side, v->x+side+2, v->y+side, v->y+side+2,
                 v->challenge.pole, v->weights);
    for (j = AIR_PARTS; j; --j)
        sum = zk_add(q[j-1], zk_scale(sum, t));
    if (e.failed || !zk_equal(e.value, zk_scale(sum, vanish)))
        return AIR_QUOTIENT;
    *word = air_batch(v->x+side, v->y+side, v->parts+side, v->batch);
    return AIR_OK;
}

static AirError query(Verifier *v, unsigned serial)
{
    const AirChallenges *k = &v->challenge;
    unsigned n = v->c.shape.n, i = air_query(n, k->seal, serial);
    unsigned positions[4] = {i, i+n/2, (i+16)%n, (i+n/2+16)%n};
    unsigned j;
    ZkE pair[2], folded;
    AirError e;
    for (j = 0; j < 4; ++j) {
        e = opening(v, 0, positions[j], v->x+j);
        if (e)
            return e;
    }
    for (j = 0; j < 4; ++j) {
        e = opening(v, 1, positions[j], v->y+j);
        if (e)
            return e;
    }
    for (j = 0; j < 2; ++j) {
        e = opening(v, 2, positions[j], v->parts+j);
        if (e)
            return e;
        e = check_quotient(v, j, air_point(n, 0, positions[j]), pair+j);
        if (e)
            return e;
    }
    folded = zk_fold(pair[0], pair[1], air_point(n, 0, i), k->fold[0]);
    for (j = 1; j < v->c.shape.rounds; ++j) {
        unsigned half = n >> (j+1), sign = i >= half;
        i %= half;
        e = opening(v, j+2, i, &pair[0]);
        if (!e)
            e = opening(v, j+2, i+half, &pair[1]);
        if (e)
            return e;
        if (!zk_equal(folded, pair[sign]))
            return AIR_FOLD;
        folded = zk_fold(pair[0], pair[1], air_point(n, j, i), k->fold[j]);
    }
    return zk_equal(folded, k->constant) ? AIR_OK : AIR_FINAL;
}

static AirError check_proof(Verifier *v, const AirStatement *s, const AirTags *tags,
                            const AirSessionDigest *session, const AirInitial *first,
                            const unsigned char *data, size_t n)
{
    unsigned char bytes[AIR_PUBLIC_CAP];
    size_t length;
    unsigned i;
    ZkFp g;
    AirError e = air_compile_session(s, tags, &v->c);
    if (e)
        return e;
    if (n != v->c.shape.bytes)
        return AIR_LENGTH;
    e = air_encode(s, bytes, sizeof(bytes), &length);
    if (e)
        return e;
    v->p = data;
    v->left = n;
    v->challenge.root[0] = first->digest;
    e = public_coins(v, zk_raw_hash(bytes, (ZkLength){length}), session);
    if (e)
        return e;
    air_powers(v->weights, v->challenge.alpha, AIR_IDENTITIES);
    air_powers(v->batch, v->challenge.lambda, AIR_BATCH+1);
    g = zk_pow((ZkFp){7}, (ZK_PRIME-1)/v->c.shape.m);
    v->domain[0].v = 1;
    for (i = 1; i < v->c.shape.m; ++i)
        v->domain[i] = zk_fmul(v->domain[i-1], g);
    for (i = 0; i < AIR_QUERIES; ++i) {
        e = query(v, i);
        if (e)
            return e;
    }
    return v->left ? AIR_LENGTH : AIR_OK;
}

static AirError verify_with(const AirStatement *s, const AirTags *tags,
                            const AirSessionDigest *session, const AirInitial *first,
                            const unsigned char *data, size_t n)
{
    Verifier *v;
    AirError e;
    if (!s || !first || !data)
        return AIR_ARGUMENT;
    if (n > AIR_PROOF_CAP)
        return AIR_LENGTH;
    v = malloc(sizeof(*v));
    if (!v)
        return AIR_MEMORY;
    e = check_proof(v, s, tags, session, first, data, n);
    free(v);
    return e;
}

AirError air_verify(const AirStatement *s, const AirInitial *first,
                    const unsigned char *data, size_t n)
{
    return verify_with(s, NULL, NULL, first, data, n);
}

/* NULL tags or a NULL digest would select a part of the S9 verifier. */
AirError air_verify_session(const AirStatement *s, const AirTags *tags,
                            const AirSessionDigest *session, const AirInitial *first,
                            const unsigned char *data, size_t n)
{
    if (!tags || !session)
        return AIR_ARGUMENT;
    return verify_with(s, tags, session, first, data, n);
}

AirError air_read_public(AirStatement *s)
{
    unsigned char buf[AIR_PUBLIC_CAP], le[4];
    unsigned n;
    if (fread(le, 1, 4, stdin) != 4)
        return AIR_LENGTH;
    n = zk_read(le);
    if (n > sizeof(buf) || fread(buf, 1, n, stdin) != n)
        return AIR_LENGTH;
    return air_decode(buf, n, s);
}

int air_refuse(AirError e)
{
    fprintf(stderr, "langc: %s\n", air_error(e));
    return 1;
}

int air_verify_input(const char *root)
{
    AirStatement s;
    AirInitial first;
    AirShape shape;
    AirError e;
    unsigned char *data;
    Digest d;
    if (!root || strlen(root) != 64)
        return air_refuse(AIR_FORMAT);
    memcpy(d.hex, root, 65);
    if (!air_from_hex(&d, &first.digest))
        return air_refuse(AIR_FORMAT);
    e = air_read_public(&s);
    if (!e)
        e = air_shape(&s, &shape);
    if (e)
        return air_refuse(e);
    data = malloc(shape.bytes);
    if (!data)
        return air_refuse(AIR_MEMORY);
    if (fread(data, 1, shape.bytes, stdin) != shape.bytes ||
        fgetc(stdin) != EOF || ferror(stdin))
        e = AIR_LENGTH;
    else
        e = air_verify(&s, &first, data, shape.bytes);
    free(data);
    if (e)
        return air_refuse(e);
    return puts("ok") == EOF || fflush(stdout) ? 2 : 0;
}
