/* Verification has no prover, allocation, file or random dependency. */
#include "proof_internal.h"
#include <string.h>

typedef struct {
    const unsigned char *next;
    ZkLength left;
} Reader;

typedef struct {
    ZkDigest root[ZK_ROUNDS_MAX], seal;
    ZkE lambda, alpha[ZK_ROUNDS_MAX], constant;
} Statement;

static const unsigned char *take(Reader *r, size_t count)
{
    const unsigned char *p = r->next;
    if (count > r->left.n)
        return NULL;
    r->left.n -= count;
    r->next += count;
    return p;
}

static ZkStatus statement(Reader *r, const ZkClaim *c, const ZkShape *s,
                          const ZkCommitment *expected, Statement *st)
{
    unsigned j;
    ZkFp value;
    ZkTranscript tr;
    const unsigned char *head = take(r,ZK_HEADER), *p;
    if (!head)
        return ZK_SHORT;
    if (memcmp(head,"KILNFRI1",8))
        return ZK_FORMAT;
    if (zk_read(head+8) != s->rows.n || zk_read(head+12) != s->degree.n ||
        zk_read(head+16) != s->points.n || zk_read(head+20) != s->rounds.n ||
        zk_read(head+24) != s->queries.n)
        return ZK_SIZE;
    if (!zk_decode_f(head+60,&value))
        return ZK_FIELD;
    if (memcmp(head+28,c->context.bytes,32) || c->value.v != value.v)
        return ZK_PUBLIC;
    for (j = 0; j < s->rounds.n; ++j) {
        p = take(r,32);
        if (!p)
            return ZK_SHORT;
        if (!j && memcmp(p,expected->bytes,32))
            return ZK_COMMITMENT;
        memcpy(st->root[j].bytes,p,32);
    }
    p = take(r,48);
    if (!p)
        return ZK_SHORT;
    if (!zk_decode_e(p,&st->constant))
        return ZK_FIELD;
    tr = zk_begin(head);
    for (j = 0; j < s->rounds.n; ++j) {
        ZkRound round = {j};
        zk_bind(&tr,round,st->root[j]);
        if (!j && !zk_challenge(&tr,round,ZK_BATCH,&st->lambda))
            return ZK_CHALLENGE;
        if (!zk_challenge(&tr,round,ZK_FOLD_COIN,&st->alpha[j]))
            return ZK_CHALLENGE;
    }
    st->seal = zk_seal(&tr,st->constant);
    return memcmp(st->seal.bytes,p+16,32) ? ZK_TRANSCRIPT : ZK_OK;
}

static ZkStatus authenticate(Reader *r, const ZkShape *s, const Statement *st,
                             ZkRound j, ZkIndex index, ZkPair *pair)
{
    unsigned h, bytes = j.n ? 32 : 48;
    unsigned depth = s->rounds.n+2-j.n;
    const unsigned char *p = take(r,8+bytes+64);
    ZkSalt salt;
    ZkDigest node;
    if (!p)
        return ZK_SHORT;
    if (zk_read(p) != j.n || zk_read(p+4) != index.n)
        return ZK_ORDER;
    if (!zk_decode_pair(p+8,j,pair))
        return ZK_FIELD;
    memcpy(salt.bytes,p+8+bytes,64);
    node = zk_leaf(s->points,j,index,pair,&salt);
    for (h = 1; h <= depth; ++h) {
        ZkDigest sibling;
        unsigned right = index.n & 1;
        p = take(r,32);
        if (!p)
            return ZK_SHORT;
        memcpy(sibling.bytes,p,32);
        index.n >>= 1;
        node = right ? zk_node(s->points,j,h,index,sibling,node)
                     : zk_node(s->points,j,h,index,node,sibling);
    }
    if (memcmp(node.bytes,st->root[j.n].bytes,32))
        return ZK_OPENING;
    return ZK_OK;
}

static ZkStatus verify_query(Reader *r, const ZkShape *s, const Statement *st,
                             ZkFp value, ZkIndex query)
{
    ZkIndex point = zk_query(st->seal,query,s->points);
    ZkE folded = {{0},{0}};
    unsigned j;
    for (j = 0; j < s->rounds.n; ++j) {
        unsigned half = s->points.n >> (j+1);
        ZkRound round = {j};
        ZkIndex index = {point.n % half};
        ZkPair pair;
        ZkFp x;
        ZkStatus status = authenticate(r,s,st,round,index,&pair);
        if (status != ZK_OK)
            return status;
        if (!zk_point(s,round,index,&x))
            return ZK_SIZE;
        if (!j) {
            ZkFp opposite = zk_fsub((ZkFp){0},x);
            pair.y[0] = zk_combine(pair.w[0],pair.y[0],value,x,st->lambda);
            pair.y[1] = zk_combine(pair.w[1],pair.y[1],value,opposite,st->lambda);
        } else if (!zk_equal(pair.y[point.n >= half],folded)) {
            return ZK_FOLD;
        }
        folded = zk_fold(pair.y[0],pair.y[1],x,st->alpha[j]);
        point = index;
    }
    return zk_equal(folded,st->constant) ? ZK_OK : ZK_FINAL;
}

ZkStatus zk_verify(const ZkClaim *c, const ZkCommitment *expected, ZkView proof)
{
    ZkShape shape;
    ZkStatus status;
    Statement st;
    unsigned t;
    Reader r = {proof.data, proof.length};
    if (!c || !expected || !proof.data)
        return ZK_ARGUMENT;
    if (!zk_domain(c->rows,&shape))
        return ZK_SIZE;
    if (c->value.v >= ZK_PRIME)
        return ZK_FIELD;
    if (proof.length.n != shape.proof.n)
        return proof.length.n < shape.proof.n ? ZK_SHORT : ZK_TRAILING;
    status = statement(&r,c,&shape,expected,&st);
    if (status != ZK_OK)
        return status;
    for (t = 0; t < shape.queries.n; ++t) {
        status = verify_query(&r,&shape,&st,c->value,(ZkIndex){t});
        if (status != ZK_OK)
            return status;
    }
    return r.left.n ? ZK_TRAILING : ZK_OK;
}
