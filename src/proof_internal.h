#ifndef KILN_PROOF_INTERNAL_H
#define KILN_PROOF_INTERNAL_H

#include "proof.h"

enum { ZK_DOMAIN_MAX = 16384, ZK_ROUNDS_MAX = 11, ZK_HEADER = 68 };
typedef struct { ZkFp a, b; } ZkE;
typedef struct { unsigned n; } ZkPoints;
typedef struct { unsigned n; } ZkDegree;
typedef struct { unsigned n; } ZkRounds;
typedef struct { unsigned n; } ZkQueries;
typedef struct { unsigned n; } ZkIndex;
typedef struct { unsigned n; } ZkRound;
typedef struct { unsigned char bytes[32]; } ZkDigest;
typedef struct { unsigned char bytes[64]; } ZkSalt;
typedef struct { ZkDigest state; } ZkTranscript;
typedef struct { ZkFp w[2]; ZkE y[2]; } ZkPair;
typedef enum { ZK_BATCH = 6, ZK_FOLD_COIN = 7 } ZkChallenge;

typedef struct {
    ZkRows rows;
    ZkDegree degree;
    ZkPoints points;
    ZkRounds rounds;
    ZkQueries queries;
    ZkLength proof, entropy;
} ZkShape;

/* The arithmetic primitives take canonical operands. Check all external
   residues and dimensions at entry. Inversion also checks zero. */
ZkFp zk_fadd(ZkFp a, ZkFp b);
ZkFp zk_fsub(ZkFp a, ZkFp b);
ZkFp zk_fmul(ZkFp a, ZkFp b);
ZkFp zk_pow(ZkFp a, uint64_t n);
int zk_inv(ZkFp a, ZkFp *inverse);
ZkE zk_add(ZkE a, ZkE b);
ZkE zk_sub(ZkE a, ZkE b);
ZkE zk_scale(ZkE a, ZkFp k);
ZkE zk_mul(ZkE a, ZkE b);
int zk_einv(ZkE a, ZkE *inverse);
int zk_equal(ZkE a, ZkE b);
void zk_word(unsigned char *p, uint32_t n);
uint32_t zk_read(const unsigned char *p);
void zk_encode_f(unsigned char *p, ZkFp a);
void zk_encode_e(unsigned char *p, ZkE a);
int zk_decode_f(const unsigned char *p, ZkFp *a);
int zk_decode_e(const unsigned char *p, ZkE *a);
int zk_size(size_t base, size_t count, size_t unit, size_t cap, ZkLength *size);
int zk_domain(ZkRows rows, ZkShape *out);
int zk_point(const ZkShape *shape, ZkRound round, ZkIndex index, ZkFp *out);
int zk_transform(const ZkShape *shape, ZkE *terms, ZkPoints capacity);

ZkDigest zk_raw_hash(const unsigned char *data, ZkLength length);
void zk_header(unsigned char *data, const ZkClaim *claim, const ZkShape *shape);
void zk_encode_pair(unsigned char *data, ZkRound round, const ZkPair *pair);
int zk_decode_pair(const unsigned char *data, ZkRound round, ZkPair *pair);
ZkDigest zk_leaf(ZkPoints n, ZkRound round, ZkIndex i, const ZkPair *pair,
                 const ZkSalt *salt);
ZkDigest zk_node(ZkPoints n, ZkRound round, unsigned height, ZkIndex i,
                 ZkDigest left, ZkDigest right);
ZkTranscript zk_begin(const unsigned char *header);
void zk_bind(ZkTranscript *tr, ZkRound round, ZkDigest root);
int zk_challenge(ZkTranscript *tr, ZkRound round, ZkChallenge tag, ZkE *out);
ZkDigest zk_seal(const ZkTranscript *tr, ZkE constant);
ZkIndex zk_query(ZkDigest seal, ZkIndex query, ZkPoints points);
ZkE zk_combine(ZkFp w, ZkE noise, ZkFp value, ZkFp x, ZkE lambda);
ZkE zk_fold(ZkE plus, ZkE minus, ZkFp x, ZkE alpha);

#endif
