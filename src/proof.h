#ifndef KILN_PROOF_H
#define KILN_PROOF_H

#include <stddef.h>
#include <stdint.h>

/* Masked low-degree component. See docs/PROOF.md for the claim,
   byte order and limits. This does not check a Kiln execution. */
#define ZK_PRIME UINT64_C(18446744069414584321)
enum {
    ZK_ROWS_MIN = 8, ZK_ROWS_MAX = 1024,
    ZK_PROOF_CAP = 763860, ZK_RANDOM_CAP = 1375744
};

typedef struct { uint64_t v; } ZkFp;
typedef struct { unsigned n; } ZkRows;
typedef struct { size_t n; } ZkLength;
typedef struct { unsigned char bytes[32]; } ZkCommitment;
typedef struct { unsigned char bytes[32]; } ZkContext;

typedef struct {
    ZkRows rows;
    ZkContext context;
    ZkFp value;
} ZkClaim;

typedef struct {
    const ZkFp *coeff;
    ZkRows rows;
} ZkWitness;

typedef struct {
    ZkLength length;
    unsigned char bytes[ZK_PROOF_CAP];
} ZkProof;

typedef struct {
    const unsigned char *data;
    ZkLength length;
} ZkView;

typedef enum {
    ZK_OK, ZK_ARGUMENT, ZK_SIZE, ZK_FIELD, ZK_CLAIM, ZK_SPACE, ZK_RANDOM,
    ZK_SHORT, ZK_TRAILING, ZK_FORMAT, ZK_PUBLIC, ZK_COMMITMENT,
    ZK_CHALLENGE, ZK_TRANSCRIPT, ZK_ORDER, ZK_OPENING, ZK_FOLD, ZK_FINAL
} ZkStatus;

/* Use disjoint objects. Supply exactly rows.n coefficients in ascending
   order. Keep only the first length.n proof bytes on success. A failure
   clears the root and length. The prover takes fresh private randomness. */
ZkStatus zk_prove(const ZkClaim *claim, ZkWitness witness,
                  ZkCommitment *root, ZkProof *proof);

/* Use the original public claim and expected root from the caller.
   The verifier takes a byte span. It needs no secret or random source. */
ZkStatus zk_verify(const ZkClaim *claim, const ZkCommitment *expected, ZkView proof);

#endif
