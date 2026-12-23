/* The proof format uses raw SHA3-256 bytes. Leave the existing content
   and cache encodings alone. All proof frames have a fixed layout. */
#include "proof_internal.h"
#include "sha3.h"
#include <string.h>

static unsigned digit(char c)
{
    return c <= '9' ? c - '0' : c - 'a' + 10;
}

ZkDigest zk_raw_hash(const unsigned char *data, ZkLength length)
{
    ZkDigest digest;
    char hex[65];
    unsigned i;
    sha3_256(hex, data, length.n);
    for (i = 0; i < 32; ++i)
        digest.bytes[i] = (unsigned char)(16*digit(hex[2*i])+digit(hex[2*i+1]));
    return digest;
}

typedef struct { unsigned char bytes[9+124]; } Frame;

#ifdef KILN_PROOF_TEST
void zk_test_frame(unsigned, const unsigned char *, ZkLength, ZkDigest *);
#endif

/* Only the nine fixed payload sizes below reach this function. */
static ZkDigest frame(unsigned tag, Frame *f, unsigned size)
{
    ZkDigest digest;
    memcpy(f->bytes, "KZP1", 4);
    f->bytes[4] = (unsigned char)tag;
    zk_word(f->bytes+5, size);
    digest = zk_raw_hash(f->bytes, (ZkLength){9+size});
#ifdef KILN_PROOF_TEST
    zk_test_frame(tag, f->bytes+9, (ZkLength){size}, &digest);
#endif
    return digest;
}

void zk_header(unsigned char *data, const ZkClaim *c, const ZkShape *s)
{
    memcpy(data, "KILNFRI1", 8);
    zk_word(data+8, s->rows.n);
    zk_word(data+12, s->degree.n);
    zk_word(data+16, s->points.n);
    zk_word(data+20, s->rounds.n);
    zk_word(data+24, s->queries.n);
    memcpy(data+28, c->context.bytes, 32);
    zk_encode_f(data+60, c->value);
}

void zk_encode_pair(unsigned char *p, ZkRound round, const ZkPair *pair)
{
    if (!round.n) {
        zk_encode_f(p, pair->w[0]);
        zk_encode_f(p+8, pair->w[1]);
        p += 16;
    }
    zk_encode_e(p, pair->y[0]);
    zk_encode_e(p+16, pair->y[1]);
}

int zk_decode_pair(const unsigned char *p, ZkRound round, ZkPair *pair)
{
    ZkPair tmp = {0};
    if (!round.n) {
        if (!zk_decode_f(p, &tmp.w[0]) || !zk_decode_f(p+8, &tmp.w[1]))
            return 0;
        p += 16;
    }
    if (!zk_decode_e(p, &tmp.y[0]) || !zk_decode_e(p+16, &tmp.y[1]))
        return 0;
    *pair = tmp;
    return 1;
}

ZkDigest zk_leaf(ZkPoints n, ZkRound round, ZkIndex i, const ZkPair *pair,
                 const ZkSalt *salt)
{
    Frame f;
    unsigned char *p = f.bytes+9;
    unsigned size = round.n ? 32 : 48;
    zk_word(p, n.n);
    zk_word(p+4, round.n);
    zk_word(p+8, i.n);
    zk_encode_pair(p+12, round, pair);
    memcpy(p+12+size, salt->bytes, 64);
    return frame(round.n ? 2 : 1, &f, 12+size+64);
}

ZkDigest zk_node(ZkPoints n, ZkRound round, unsigned height, ZkIndex i,
                 ZkDigest left, ZkDigest right)
{
    Frame f;
    unsigned char *p = f.bytes+9;
    zk_word(p, n.n);
    zk_word(p+4, round.n);
    zk_word(p+8, height);
    zk_word(p+12, i.n);
    memcpy(p+16, left.bytes, 32);
    memcpy(p+48, right.bytes, 32);
    return frame(3, &f, 80);
}

ZkTranscript zk_begin(const unsigned char *header)
{
    Frame f;
    memcpy(f.bytes+9, header, ZK_HEADER);
    return (ZkTranscript){frame(4, &f, ZK_HEADER)};
}

void zk_bind(ZkTranscript *tr, ZkRound round, ZkDigest root)
{
    Frame f;
    unsigned char *p = f.bytes+9;
    memcpy(p, tr->state.bytes, 32);
    zk_word(p+32, round.n);
    memcpy(p+36, root.bytes, 32);
    tr->state = frame(5, &f, 68);
}

int zk_challenge(ZkTranscript *tr, ZkRound round, ZkChallenge tag, ZkE *out)
{
    Frame f;
    unsigned char *p = f.bytes+9;
    unsigned attempt;
    memcpy(p, tr->state.bytes, 32);
    zk_word(p+32, round.n);
    for (attempt = 0; attempt < 8; ++attempt) {
        ZkDigest h;
        zk_word(p+36, attempt);
        h = frame(tag, &f, 40);
        if (zk_decode_e(h.bytes, out)) {
            tr->state = h;
            return 1;
        }
    }
    return 0;
}

ZkDigest zk_seal(const ZkTranscript *tr, ZkE constant)
{
    Frame f;
    memcpy(f.bytes+9, tr->state.bytes, 32);
    zk_encode_e(f.bytes+41, constant);
    return frame(8, &f, 48);
}

ZkIndex zk_query(ZkDigest seal, ZkIndex query, ZkPoints points)
{
    Frame f;
    ZkDigest h;
    memcpy(f.bytes+9, seal.bytes, 32);
    zk_word(f.bytes+41, query.n);
    h = frame(9, &f, 36);
    return (ZkIndex){zk_read(h.bytes) & (points.n/2-1)};
}

/* The initial coset excludes 1. Each folding domain excludes 0. */
ZkE zk_combine(ZkFp w, ZkE noise, ZkFp value, ZkFp x, ZkE lambda)
{
    ZkFp divisor = zk_fsub(x, (ZkFp){1});
    ZkFp q = zk_fmul(zk_fsub(w,value), zk_pow(divisor,ZK_PRIME-2));
    ZkE sum = zk_add(noise,zk_scale(lambda,w));
    return zk_add(sum,zk_scale(zk_mul(lambda,lambda),q));
}

ZkE zk_fold(ZkE plus, ZkE minus, ZkFp x, ZkE alpha)
{
    ZkFp half = {(ZK_PRIME+1)/2};
    ZkE odd = zk_scale(zk_sub(plus,minus),zk_pow(x,ZK_PRIME-2));
    return zk_scale(zk_add(zk_add(plus,minus),zk_mul(alpha,odd)),half);
}
