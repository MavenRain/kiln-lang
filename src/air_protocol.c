/* Ordered frames shared by the prover and the standalone verifier. */
#include "air_internal.h"
#include "sha3.h"
#include <string.h>

static ZkDigest frame(unsigned tag, unsigned tree, unsigned n, unsigned index,
                      unsigned height, const void *p, unsigned a, const void *q, unsigned b)
{
    unsigned char prefix[28];
    Sha3 hash = {0};
    Digest text;
    ZkDigest d;
    memcpy(prefix, "K9F1", 4);
    zk_word(prefix+4, tag);
    zk_word(prefix+8, tree);
    zk_word(prefix+12, n);
    zk_word(prefix+16, index);
    zk_word(prefix+20, height);
    zk_word(prefix+24, a+b);
    sha3_feed(&hash, prefix, sizeof(prefix));
    sha3_feed(&hash, p, a);
    if (b)
        sha3_feed(&hash, q, b);
    sha3_finish(&hash, text.hex);
    air_from_hex(&text, &d);
    return d;
}

static void magic_header(unsigned char out[32], const AirShape *s, const char *magic)
{
    memcpy(out, magic, 8);
    zk_word(out+8, s->m);
    zk_word(out+12, s->n);
    zk_word(out+16, AIR_MAIN);
    zk_word(out+20, AIR_LOOKUP);
    zk_word(out+24, AIR_PARTS);
    zk_word(out+28, AIR_QUERIES);
}

void air_header(unsigned char out[32], const AirShape *s)
{
    magic_header(out, s, "KILNSTK1");
}

void air_session_header(unsigned char out[32], const AirShape *s)
{
    magic_header(out, s, "KILNSTK2");
}

ZkDigest air_leaf(unsigned n, unsigned tree, unsigned i, const ZkSalt *salt,
                  const unsigned char *row, unsigned width)
{
    return frame(1, tree, n, i, 0, salt->bytes, 64, row, width);
}

ZkDigest air_parent(unsigned n, unsigned tree, unsigned i, unsigned height,
                    ZkDigest left, ZkDigest right)
{
    return frame(2, tree, n, i, height, left.bytes, 32, right.bytes, 32);
}

AirTranscript air_begin(const AirShape *s, const unsigned char header[32],
                        ZkDigest claim, ZkDigest first)
{
    unsigned char pair[64];
    AirTranscript t;
    t.n = s->n;
    memcpy(pair, claim.bytes, 32);
    memcpy(pair+32, header, 32);
    t.state = frame(3, 0, t.n, 0, 0, pair, 64, first.bytes, 32);
    return t;
}

/* Frame tag 8 is not in S9. Thus no S9 transcript is a session transcript. */
void air_session_begin(const AirShape *s, const unsigned char header[32],
                       const AirSessionDigest *session, const ZkDigest *first,
                       AirTranscript *out)
{
    unsigned char pair[64];
    memcpy(pair, session->digest.bytes, 32);
    memcpy(pair+32, header, 32);
    out->n = s->n;
    out->state = frame(8, 0, s->n, 0, 0, pair, 64, first->bytes, 32);
}

void air_bind(AirTranscript *t, unsigned tree, ZkDigest root)
{
    t->state = frame(4, tree, t->n, 0, 0, t->state.bytes, 32, root.bytes, 32);
}

int air_coin(AirTranscript *t, AirCoin kind, unsigned round, ZkE *coin)
{
    unsigned attempt;
    for (attempt = 0; attempt < 16; ++attempt) {
        ZkDigest trial = frame(5, kind, t->n, round, attempt, t->state.bytes, 32, NULL, 0);
        ZkE v;
        if (zk_decode_e(trial.bytes, &v) && v.b.v) {
            *coin = v;
            t->state = trial;
            return 1;
        }
    }
    return 0;
}

ZkDigest air_seal(const AirTranscript *t, ZkE value)
{
    unsigned char b[16];
    zk_encode_e(b, value);
    return frame(6, 0, t->n, 0, 0, t->state.bytes, 32, b, 16);
}

unsigned air_query(unsigned n, ZkDigest seal, unsigned query)
{
    ZkDigest d = frame(7, 0, n, query, 0, seal.bytes, 32, NULL, 0);
    return zk_read(d.bytes) & (n/2-1);
}

ZkFp air_point(unsigned n, unsigned round, unsigned i)
{
    uint64_t step = (ZK_PRIME-1)/n;
    return zk_pow((ZkFp){7}, (1 + step*i) << round);
}

void air_powers(ZkE *out, ZkE alpha, unsigned count)
{
    unsigned i;
    ZkE power = {{1},{0}};
    for (i = 0; i < count; ++i) {
        out[i] = power;
        power = zk_mul(power, alpha);
    }
}

ZkE air_batch(const AirMain *row, const AirLookup *lookup,
              const AirParts *parts, const ZkE *powers)
{
    unsigned i;
    ZkE y = parts->q[AIR_PARTS];
    for (i = 0; i < AIR_MAIN; ++i)
        y = zk_add(y, zk_scale(powers[1+i], row->x[i]));
    for (i = 0; i < AIR_LOOKUP; ++i)
        y = zk_add(y, zk_mul(powers[1+AIR_MAIN+i], lookup->y[i]));
    for (i = 0; i < AIR_PARTS; ++i)
        y = zk_add(y, zk_mul(powers[1+AIR_MAIN+AIR_LOOKUP+i], parts->q[i]));
    return y;
}

unsigned air_width(unsigned tree)
{
    return tree == 0 ? AIR_ROW_BYTES : tree == 1 ? 16*AIR_LOOKUP :
           tree == 2 ? 16*AIR_MASKED : 16;
}

void air_serialize(unsigned tree, const void *values, unsigned char *bytes)
{
    unsigned i;
    if (tree == 0) {
        const AirMain *row = values;
        for (i = 0; i < AIR_MAIN; ++i)
            zk_encode_f(bytes+8*i, row->x[i]);
    } else {
        const ZkE *x = tree == 1 ? ((const AirLookup *)values)->y :
                       tree == 2 ? ((const AirParts *)values)->q : (const ZkE *)values;
        for (i = 0; i < air_width(tree)/16; ++i)
            zk_encode_e(bytes+16*i, x[i]);
    }
}
