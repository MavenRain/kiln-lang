/* Exercise the real entropy source and the unmodified library. */
#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE
#include "pvector.h"
#include <time.h>

static ZkProof a, b;
static ZkFp coefficients[1024];
static double max_prove, max_verify;

static double seconds(void)
{
    struct timespec t;
    REQUIRE(!clock_gettime(CLOCK_MONOTONIC, &t));
    return t.tv_sec + t.tv_nsec / 1000000000.0;
}

static void run(ZkClaim claim, ZkWitness w, ZkCommitment *root, ZkProof *proof)
{
    double start = seconds(), took;
    REQUIRE(zk_prove(&claim,w,root,proof) == ZK_OK);
    took = seconds() - start;
    REQUIRE(took >= 0 && took < 60);
    if (took > max_prove)
        max_prove = took;
    REQUIRE(proof->length.n == (claim.rows.n == 8 ? 4276 : 763860));
    start = seconds();
    REQUIRE(zk_verify(&claim,root,view(proof)) == ZK_OK);
    took = seconds() - start;
    REQUIRE(took >= 0 && took < 60);
    if (took > max_verify)
        max_verify = took;
    REQUIRE(zk_verify(&claim,root,view(proof)) == ZK_OK);
}

int main(void)
{
    unsigned m;
    Silent check_io = silent();
    for (m = 8; m <= 1024; m *= 128) {
        ZkClaim claim = instance(m);
        ZkWitness w = witness(coefficients,m);
        ZkCommitment x, y;
        run(claim,w,&x,&a);
        run(claim,w,&y,&b);
        REQUIRE(memcmp(x.bytes,y.bytes,32));
        REQUIRE(memcmp(a.bytes,b.bytes,a.length.n));
        REQUIRE(zk_verify(&claim,&y,view(&a)) == ZK_COMMITMENT);
        memset(coefficients,0,sizeof(coefficients));
        claim.value.v = 0;
        run(claim,w,&x,&a);
        coefficients[m-1].v = UINT64_C(18446744069414584320);
        claim.value = coefficients[m-1];
        run(claim,w,&x,&a);
    }
    unheard(check_io);
    printf("s8 fresh: 8 proofs, 8 replays, 2 refused, max seconds %.6f prove %.6f verify\n",
           max_prove, max_verify);
    return 0;
}
