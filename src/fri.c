/* Bounded prover. The caller gets only the root and finished proof.
   No caller-supplied seed or deterministic production path exists. */
#include "proof_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    ZkFp w[ZK_DOMAIN_MAX];
    ZkE noise[ZK_DOMAIN_MAX];
    ZkE layers[2*ZK_DOMAIN_MAX];
    ZkSalt salts[ZK_DOMAIN_MAX];
    ZkDigest trees[2*ZK_DOMAIN_MAX];
} Scratch;

typedef char ZkScratchSize[sizeof(Scratch) == 3014656 ? 1 : -1];

typedef struct {
    FILE *file;
    ZkLength left;
} PrivateSource;

typedef struct {
    ZkRound round;
    ZkPoints width;
    ZkE *at;
    ZkSalt *salt;
    ZkDigest *tree;
} Layer;

typedef struct {
    unsigned char *next;
    ZkLength left;
} Writer;

static unsigned char *space(Writer *writer, size_t count)
{
    unsigned char *p = writer->next;
    if (count > writer->left.n)
        return NULL;
    writer->next += count;
    writer->left.n -= count;
    return p;
}

static void discard(void *data, size_t n)
{
    volatile unsigned char *p = data;
    while (n) {
        *p++ = 0;
        --n;
    }
}

static int random_block(PrivateSource *source, unsigned char bytes[64])
{
    if (source->left.n < 64 || fread(bytes,1,64,source->file) != 64 ||
        ferror(source->file))
        return 0;
    source->left.n -= 64;
    return 1;
}

static int random_fp(PrivateSource *source, ZkFp *out)
{
    unsigned char block[64];
    unsigned i;
    int ok = 0;
    if (random_block(source,block))
        for (i = 0; i < 64; i += 8)
            if (zk_decode_f(block+i,out)) {
                ok = 1;
                break;
            }
    discard(block,sizeof(block));
    return ok;
}

static ZkStatus mask(Scratch *work, const ZkShape *s, ZkWitness input,
                     PrivateSource *source)
{
    unsigned i, m = s->rows.n;
    ZkE *temp = work->layers;
    for (i = 0; i < m; ++i) {
        ZkFp b;
        if (!random_fp(source,&b))
            return ZK_RANDOM;
        temp[i] = (ZkE){zk_fsub(input.coeff[i],b),{0}};
        temp[i+m] = (ZkE){b,{0}};
        discard(&b,sizeof(b));
    }
    for (i = 0; i < s->degree.n; ++i) {
        ZkE *a = &work->noise[i];
        if (!random_fp(source,&a->a) || !random_fp(source,&a->b))
            return ZK_RANDOM;
    }
    if (!zk_transform(s,temp,s->points) || !zk_transform(s,work->noise,s->points))
        return ZK_SIZE;
    for (i = 0; i < s->points.n; ++i)
        work->w[i] = temp[i].a;
    return ZK_OK;
}

/* The preceding trees contain 2*(N-width) nodes and N-width salts.
   Keep heap index 0 unused in each tree. The leaf base is width/2. */
static Layer layer(Scratch *work, ZkPoints points, ZkRound round)
{
    unsigned width = points.n >> round.n;
    unsigned base = points.n - width;
    return (Layer){round, {width}, work->layers+2*base,
                   work->salts+base, work->trees+2*base};
}

static ZkPair values(const Scratch *work, Layer data, ZkIndex i)
{
    unsigned a = i.n, b = i.n + data.width.n/2;
    ZkPair pair = {0};
    if (!data.round.n) {
        pair.w[0] = work->w[a];
        pair.w[1] = work->w[b];
        pair.y[0] = work->noise[a];
        pair.y[1] = work->noise[b];
    } else {
        pair.y[0] = data.at[a];
        pair.y[1] = data.at[b];
    }
    return pair;
}

static int commit_tree(Scratch *work, ZkPoints n, Layer data, PrivateSource *source)
{
    unsigned span = data.width.n/2, i, height = 0;
    for (i = 0; i < span; ++i) {
        ZkPair pair = values(work,data,(ZkIndex){i});
        if (!random_block(source,data.salt[i].bytes))
            return 0;
        data.tree[span+i] = zk_leaf(n,data.round,(ZkIndex){i},&pair,&data.salt[i]);
    }
    while (span > 1) {
        span /= 2;
        ++height;
        for (i = 0; i < span; ++i) {
            unsigned child = 2*(span+i);
            data.tree[span+i] = zk_node(n,data.round,height,(ZkIndex){i},
                                       data.tree[child],data.tree[child+1]);
        }
    }
    return 1;
}

static int fold_layer(const Scratch *work, const ZkShape *s, Layer data,
                      ZkFp v, ZkE lambda, ZkE alpha)
{
    unsigned i, n = data.width.n, half = n/2;
    ZkFp x, step = zk_pow((ZkFp){7},(ZK_PRIME-1)/n);
    ZkE *next = data.at + n;
    if (!zk_point(s,data.round,(ZkIndex){0},&x))
        return 0;
    for (i = 0; i < half; ++i) {
        if (!data.round.n) {
            ZkFp opposite = zk_fsub((ZkFp){0},x);
            data.at[i] = zk_combine(work->w[i],work->noise[i],v,x,lambda);
            data.at[i+half] = zk_combine(work->w[i+half],work->noise[i+half],
                                         v,opposite,lambda);
        }
        next[i] = zk_fold(data.at[i],data.at[i+half],x,alpha);
        x = zk_fmul(x,step);
    }
    return 1;
}

static int opening(Writer *out, const Scratch *work, Layer data, ZkIndex i)
{
    ZkPair pair = values(work,data,i);
    unsigned bytes = data.round.n ? 32 : 48;
    unsigned at = data.width.n/2+i.n;
    unsigned char *p = space(out,8+bytes+64);
    if (!p)
        return 0;
    zk_word(p,data.round.n);
    zk_word(p+4,i.n);
    zk_encode_pair(p+8,data.round,&pair);
    memcpy(p+8+bytes,data.salt[i.n].bytes,64);
    for (; at > 1; at >>= 1) {
        p = space(out,32);
        if (!p)
            return 0;
        memcpy(p,data.tree[at^1].bytes,32);
    }
    return 1;
}

static ZkStatus prove_layers(Scratch *work, const ZkShape *s, const ZkClaim *claim,
                             PrivateSource *source, Writer *out)
{
    unsigned t, j;
    ZkE lambda = {{0},{0}}, alpha, *last;
    ZkDigest seal;
    ZkTranscript tr;
    unsigned char *p = space(out,ZK_HEADER);
    if (!p)
        return ZK_SIZE;
    zk_header(p,claim,s);
    tr = zk_begin(p);
    for (j = 0; j < s->rounds.n; ++j) {
        Layer data = layer(work,s->points,(ZkRound){j});
        if (!commit_tree(work,s->points,data,source))
            return ZK_RANDOM;
        p = space(out,32);
        if (!p)
            return ZK_SIZE;
        memcpy(p,data.tree[1].bytes,32);
        zk_bind(&tr,data.round,data.tree[1]);
        if (!j && !zk_challenge(&tr,data.round,ZK_BATCH,&lambda))
            return ZK_CHALLENGE;
        if (!zk_challenge(&tr,data.round,ZK_FOLD_COIN,&alpha))
            return ZK_CHALLENGE;
        if (!fold_layer(work,s,data,claim->value,lambda,alpha))
            return ZK_SIZE;
    }
    last = layer(work,s->points,(ZkRound){j}).at;
    for (t = 1; t < 8; ++t)
        if (!zk_equal(last[0],last[t]))
            return ZK_FINAL;
    seal = zk_seal(&tr,last[0]);
    p = space(out,48);
    if (!p)
        return ZK_SIZE;
    zk_encode_e(p,last[0]);
    memcpy(p+16,seal.bytes,32);
    for (t = 0; t < s->queries.n; ++t) {
        ZkIndex index = zk_query(seal,(ZkIndex){t},s->points);
        for (j = 0; j < s->rounds.n; ++j) {
            Layer data = layer(work,s->points,(ZkRound){j});
            index.n %= data.width.n/2;
            if (!opening(out,work,data,index))
                return ZK_SIZE;
        }
    }
    return out->left.n ? ZK_SIZE : ZK_OK;
}

ZkStatus zk_prove(const ZkClaim *c, ZkWitness input,
                  ZkCommitment *root, ZkProof *proof)
{
    unsigned i;
    ZkShape shape;
    ZkStatus result;
    Scratch *work;
    PrivateSource rng;
    Writer out;
    ZkFp value = {0};
    if (root)
        memset(root,0,sizeof(*root));
    if (proof)
        proof->length.n = 0;
    if (!c || !input.coeff || !proof || !root)
        return ZK_ARGUMENT;
    if (!zk_domain(c->rows,&shape) || input.rows.n != c->rows.n)
        return ZK_SIZE;
    if (c->value.v >= ZK_PRIME)
        return ZK_FIELD;
    for (i = 0; i < input.rows.n; ++i) {
        if (input.coeff[i].v >= ZK_PRIME)
            return ZK_FIELD;
        value = zk_fadd(value,input.coeff[i]);
    }
    if (value.v != c->value.v)
        return ZK_CLAIM;
    work = malloc(sizeof(*work));
    if (!work)
        return ZK_SPACE;
    out = (Writer){proof->bytes,shape.proof};
    rng.left = shape.entropy;
    rng.file = fopen("/dev/urandom","rb");
    result = ZK_RANDOM;
    if (rng.file) {
        result = mask(work,&shape,input,&rng);
        if (result == ZK_OK)
            result = prove_layers(work,&shape,c,&rng,&out);
        if ((fclose(rng.file) || rng.left.n) && result == ZK_OK)
            result = ZK_RANDOM;
    }
    discard(work,sizeof(*work));
    free(work);
    if (result != ZK_OK) {
        discard(proof->bytes,shape.proof.n-out.left.n);
        return result;
    }
    memcpy(root->bytes,proof->bytes+ZK_HEADER,32);
    proof->length = shape.proof;
    return ZK_OK;
}
