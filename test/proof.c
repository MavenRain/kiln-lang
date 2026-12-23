/* Fixed tapes and failures exist only in this test process. The
   production gate also runs the public API with no interposition. */
#include "pvector.h"
#include "../src/proof_internal.h"

void field_checks(FILE *, const char *);

enum Fault { NONE, SPACE, OPEN, SHORT, READ, CLOSE, BAD_BLOCK, SEVEN, TOO_MUCH };
static enum Fault fault;
static size_t used, limit, allocation, reads, peak;
static unsigned opens, closes, releases, starts, attempts, watch, invalid;
static int force_zero;
static uintptr_t mark;
static ZkProof proof, sample;
static ZkFp coeff[1024];
static unsigned vectors, pairs, proofs, refusals, repeats, signs;
static unsigned counts[10];
static int record;
static unsigned char first[11][48], queries[768];
static ZkDigest leaves[11], parents[11], roots[11], bound[11], alpha[11];
static ZkDigest initial, lambda, seal;

static unsigned integer(const unsigned char *s)
{
    return s[0] + 256U*s[1] + 65536U*s[2] + 16777216U*s[3];
}

static void depth(const void *here)
{
    uintptr_t now = (uintptr_t)here;
    size_t size = now > mark ? now-mark : mark-now;
    if (mark && size > peak)
        peak = size;
}

void zk_test_frame(unsigned tag, const unsigned char *s, ZkLength n, ZkDigest *h)
{
    unsigned j = 0;
    depth(&j);
    REQUIRE(tag >= 1 && tag <= 9);
    ++counts[tag];
    if (watch == tag) {
        unsigned trial = integer(s+36);
        ++attempts;
        REQUIRE(trial < 8);
        if (trial < invalid)
            memset(h->bytes, 255, 32);
        else if (force_zero)
            memset(h->bytes, 0, 32);
    }
    if (!record)
        return;
    if (tag <= 3) {
        j = integer(s+4);
        REQUIRE(j < 11);
        if (tag < 3 && !integer(s+8)) {
            REQUIRE(n.n == (j ? 108 : 124));
            memcpy(first[j], s+12, j ? 32 : 48);
            leaves[j] = *h;
        }
        if (tag == 3 && integer(s+8) == 1 && !integer(s+12))
            parents[j] = *h;
    } else if (tag == 4) {
        REQUIRE(n.n == 68);
        initial = *h;
    } else if (tag == 5) {
        j = integer(s+32);
        REQUIRE(j < 11 && n.n == 68);
        memcpy(roots[j].bytes, s+36, 32);
        bound[j] = *h;
    } else if (tag == 6) {
        lambda = *h;
    } else if (tag == 7) {
        j = integer(s+32);
        REQUIRE(j < 11);
        alpha[j] = *h;
    } else if (tag == 8) {
        REQUIRE(n.n == 48);
        seal = *h;
    }
}

static void *reserve(size_t n)
{
    ++starts;
    allocation = n;
    REQUIRE(n == 3014656);
    return fault == SPACE ? NULL : malloc(n);
}

static void release(void *p)
{
    size_t i;
    const unsigned char *s = p;
    REQUIRE(p);
    for (i = 0; i < allocation; ++i)
        REQUIRE(s[i] == 0);
    ++releases;
    free(p);
}

static FILE *source(const char *name, const char *mode)
{
    REQUIRE(!strcmp(name, "/dev/urandom") && !strcmp(mode, "rb"));
    ++opens;
    return fault == OPEN ? NULL : stdin;
}

static size_t take(void *dst, size_t size, size_t n, FILE *fp)
{
    unsigned char *s = dst;
    size_t index = used/64, k;
    REQUIRE(fp == stdin && size == 1 && n == 64 && used < limit);
    ++reads;
    if (limit-used < n)
        n = limit-used;
    for (k = 0; k < n; ++k)
        s[k] = (unsigned char)(29*index + 17*k + 5 + (index>>8)*(k==63));
    if (!used && fault == BAD_BLOCK)
        memset(s, 255, n);
    if (!used && fault == SEVEN)
        memset(s, 255, 56);
    used += n;
    return n;
}

static int read_error(FILE *fp)
{
    REQUIRE(fp == stdin);
    return fault == READ;
}

static int finish(FILE *fp)
{
    REQUIRE(fp == stdin);
    ++closes;
    return fault == CLOSE || (fault == TOO_MUCH && used != limit) ? EOF : 0;
}

#define malloc reserve
#define free release
#define fopen source
#define fread take
#define ferror read_error
#define fclose finish
#include "../src/fri.c"
#undef malloc
#undef free
#undef fopen
#undef fread
#undef ferror
#undef fclose

static void setup(unsigned m, enum Fault f)
{
    fault = f;
    used = reads = opens = closes = starts = releases = attempts = 0;
    force_zero = record = watch = invalid = 0;
    limit = 64 * (21*m-8);
    if (f == SHORT)
        --limit;
    if (f == TOO_MUCH)
        ++limit;
    memset(counts, 0, sizeof(counts));
}

static void answer(FILE *fp, const char *name, const unsigned char *data, unsigned n)
{
    vector(fp, name, data, n);
    ++vectors;
}

static void compare(FILE *fp, unsigned m, ZkCommitment root)
{
    unsigned id, r = 4, j, i, t, n = 16*m, q = m < 384 ? m/2 : 192;
    size_t cursor;
    ZkDigest h;
    unsigned char seen[8192] = {0};
    while ((1U<<r) < 2*m)
        ++r;
    REQUIRE(fscanf(fp, "case %u", &id) == 1 && id == m && fgetc(fp) == '\n');
    answer(fp, "start", initial.bytes, 32);
    for (j = 0; j < r; ++j) {
        answer(fp, "pair", first[j], j ? 32 : 48);
        answer(fp, "leaf", leaves[j].bytes, 32);
        answer(fp, "node", parents[j].bytes, 32);
        answer(fp, "root", roots[j].bytes, 32);
        REQUIRE(!memcmp(roots[j].bytes, proof.bytes+68+32*j, 32));
        answer(fp, "bind", bound[j].bytes, 32);
        if (!j)
            answer(fp, "lambda", lambda.bytes, 16);
        answer(fp, "alpha", alpha[j].bytes, 16);
        ++pairs;
    }
    REQUIRE(!memcmp(root.bytes, roots[0].bytes, 32));
    answer(fp, "constant", proof.bytes+68+32*r, 16);
    answer(fp, "seal", seal.bytes, 32);
    REQUIRE(!memcmp(seal.bytes, proof.bytes+84+32*r, 32));
    cursor = 116+32*r;
    for (t = 0; t < q; ++t) {
        unsigned pos = integer(proof.bytes+cursor+4);
        REQUIRE(pos < n/2);
        if (seen[pos])
            ++repeats;
        seen[pos] = 1;
        memcpy(queries+4*t, proof.bytes+cursor+4, 4);
        for (j = 0; j < r; ++j) {
            unsigned half = (n/2)>>j;
            if (j)
                signs |= pos < half ? 1 : 2;
            pos %= half;
            REQUIRE(integer(proof.bytes+cursor) == j);
            REQUIRE(integer(proof.bytes+cursor+4) == pos);
            cursor += (j ? 104 : 120) + 32*(r+2-j);
        }
    }
    REQUIRE(proof.length.n == cursor);
    answer(fp, "query", queries, 4*q);
    h = zk_raw_hash(proof.bytes, proof.length);
    answer(fp, "proof", h.bytes, 32);
    REQUIRE(counts[1] == n/2 && counts[2] == n/2-8);
    REQUIRE(counts[3] == n-8-r && counts[4] == 1);
    REQUIRE(counts[5] == r && counts[6] == 1 && counts[7] == r);
    REQUIRE(counts[8] == 1 && counts[9] == q);
    for (i = 0; i < 10; ++i)
        counts[i] = 0;
}

/* Maximal proof. The first record starts at 116 + 32*11.
   A thirteenth sibling fits. A fourteenth is trailing data. */
static void edges(ZkClaim c, const ZkCommitment *root)
{
    unsigned char *p = proof.bytes;
    unsigned char save[4];
    unsigned j;
    ZkView wire = view(&proof);
    REQUIRE(c.rows.n == 1024 && wire.length.n == 763860);
    wire.length.n -= 32;
    REQUIRE(zk_verify(&c,root,wire) == ZK_SHORT);
    wire.length.n += 64;
    REQUIRE(zk_verify(&c,root,wire) == ZK_TRAILING);
    wire = view(&proof);
    memcpy(save,p+472,4);
    for (j = 8192; j <= 8193; ++j) {
        p[472] = (unsigned char)j;
        p[473] = (unsigned char)(j >> 8);
        p[474] = p[475] = 0;
        REQUIRE(zk_verify(&c,root,wire) == ZK_ORDER);
    }
    memset(p+472,255,4);
    REQUIRE(zk_verify(&c,root,wire) == ZK_ORDER);
    memcpy(p+472,save,4);
    p[468+120+12*32] ^= 1;
    REQUIRE(zk_verify(&c,root,wire) == ZK_OPENING);
    p[468+120+12*32] ^= 1;
    /* Mutate both copies of the public input. The seal must bind it. */
    c.context.bytes[31] ^= 1;
    p[59] ^= 1;
    REQUIRE(zk_verify(&c,root,wire) == ZK_TRANSCRIPT);
    p[59] ^= 1;
    c.context.bytes[31] ^= 1;
    c.value.v ^= 1;
    p[60] ^= 1;
    REQUIRE(zk_verify(&c,root,wire) == ZK_TRANSCRIPT);
    p[60] ^= 1;
    c.value.v ^= 1;
    REQUIRE(zk_verify(&c,root,wire) == ZK_OK);
}

static void reference(FILE *fp, const char *directory)
{
    unsigned m;
    small_wire(directory, "valid.hex", &sample);
    for (m = 8; m <= 1024; m *= 2) {
        ZkClaim claim = instance(m);
        ZkCommitment root;
        ZkWitness input = witness(coeff,m);
        setup(m, NONE);
        record = 1;
        REQUIRE(zk_prove(&claim,input,&root,&proof) == ZK_OK);
        record = 0;
        REQUIRE(used == limit && reads == limit/64 && opens == 1 && closes == 1);
        REQUIRE(starts == 1 && releases == 1);
        compare(fp,m,root);
        if (m == 8)
            REQUIRE(!memcmp(proof.bytes,sample.bytes,sample.length.n));
        REQUIRE(zk_verify(&claim,&root,view(&proof)) == ZK_OK);
        ++proofs;
        if (m == 1024) {
            unsigned off = (unsigned)proof.length.n-1;
            REQUIRE(counts[1]+counts[2]+counts[3] == 19008);
            REQUIRE(proof.length.n == 763860);
            proof.bytes[off] ^= 1;
            REQUIRE(zk_verify(&claim,&root,view(&proof)) == ZK_OPENING);
            proof.bytes[off] ^= 1;
            REQUIRE(zk_verify(&claim,&root,(ZkView){proof.bytes,{763861}}) == ZK_TRAILING);
            refusals += 2;
            edges(claim,&root);
        }
    }
    REQUIRE(signs == 3 && repeats > 0);
    REQUIRE(pairs == 60 && vectors == 408);
}

static void refuse(const ZkClaim *c, ZkWitness in, ZkStatus expected)
{
    ZkCommitment root, empty = {{0}};
    memset(&root, 101, sizeof(root));
    memset(&proof, 101, sizeof(proof));
    REQUIRE(zk_prove(c,in,&root,&proof) == expected);
    REQUIRE(!proof.length.n && !memcmp(root.bytes,empty.bytes,32));
    if (starts && fault != SPACE)
        REQUIRE(releases == 1);
    if (opens && fault != OPEN)
        REQUIRE(closes == 1);
    if (expected != ZK_RANDOM && expected != ZK_CHALLENGE)
        REQUIRE(!opens && !reads);
    if (expected != ZK_RANDOM && expected != ZK_CHALLENGE && expected != ZK_SPACE)
        REQUIRE(!starts);
    ++refusals;
}

static void invalid_input(void)
{
    ZkClaim c = instance(8);
    ZkWitness in = witness(coeff,8);
    ZkCommitment root;
    setup(8, NONE);
    REQUIRE(zk_prove(&c,in,NULL,&proof) == ZK_ARGUMENT && !proof.length.n);
    memset(&root, 1, sizeof(root));
    REQUIRE(zk_prove(&c,in,&root,NULL) == ZK_ARGUMENT);
    REQUIRE(!memcmp(root.bytes, (unsigned char[32]){0}, 32));
    refusals += 2;
    refuse(NULL,in,ZK_ARGUMENT);
    refuse(&c,(ZkWitness){NULL,{8}},ZK_ARGUMENT);
    refuse(&c,(ZkWitness){coeff,{7}},ZK_SIZE);
    refuse(&c,(ZkWitness){coeff,{9}},ZK_SIZE);
    c.rows.n = 1025;
    refuse(&c,(ZkWitness){coeff,{1025}},ZK_SIZE);
    c.rows.n = 8;
    c.value.v = ZK_PRIME;
    refuse(&c,in,ZK_FIELD);
    c.value.v = 0;
    coeff[7].v = ZK_PRIME;
    refuse(&c,in,ZK_FIELD);
    coeff[7].v = 7;
    refuse(&c,in,ZK_CLAIM);
}

static void failures(void)
{
    ZkClaim c = instance(8);
    ZkWitness in = witness(coeff,8);
    ZkCommitment root;
    unsigned t;
    setup(8,SPACE);
    refuse(&c,in,ZK_SPACE);
    REQUIRE(starts == 1 && !releases && !opens);
    setup(8,OPEN);
    refuse(&c,in,ZK_RANDOM);
    REQUIRE(!reads && !closes);
    setup(8,READ);
    refuse(&c,in,ZK_RANDOM);
    REQUIRE(reads == 1);
    setup(8,SHORT);
    refuse(&c,in,ZK_RANDOM);
    REQUIRE(used == 10239);
    setup(8,TOO_MUCH);
    refuse(&c,in,ZK_RANDOM);
    REQUIRE(used == 10240 && limit == 10241);
    setup(8,CLOSE);
    refuse(&c,in,ZK_RANDOM);
    REQUIRE(used == 10240);
    setup(8,BAD_BLOCK);
    refuse(&c,in,ZK_RANDOM);
    REQUIRE(reads == 1);
    setup(8,SEVEN);
    REQUIRE(zk_prove(&c,in,&root,&proof) == ZK_OK && used == 10240);
    REQUIRE(zk_verify(&c,&root,view(&proof)) == ZK_OK);
    ++proofs;
    for (t = 6; t <= 7; ++t) {
        setup(8,NONE);
        watch = t;
        invalid = 8;
        refuse(&c,in,ZK_CHALLENGE);
        REQUIRE(attempts == 8);
        setup(8,NONE);
        REQUIRE(zk_prove(&c,in,&root,&proof) == ZK_OK);
        watch = t;
        invalid = 8;
        REQUIRE(zk_verify(&c,&root,view(&proof)) == ZK_CHALLENGE);
        REQUIRE(attempts == 8);
        ++refusals;
        setup(8,NONE);
        watch = t;
        invalid = 7;
        force_zero = 1;
        REQUIRE(zk_prove(&c,in,&root,&proof) == ZK_OK);
        REQUIRE(attempts == (t == 6 ? 8 : 32));
        REQUIRE(zk_verify(&c,&root,view(&proof)) == ZK_OK);
        REQUIRE(attempts == (t == 6 ? 16 : 64));
        ++proofs;
    }
    c = instance(1024);
    in = witness(coeff,1024);
    setup(1024,SHORT);
    refuse(&c,in,ZK_RANDOM);
    REQUIRE(used == 1375743);
    setup(1024,TOO_MUCH);
    refuse(&c,in,ZK_RANDOM);
    REQUIRE(used == 1375744 && limit == 1375745);
}

int main(int argc, char **argv)
{
    FILE *fp;
    REQUIRE(argc == 2);
    mark = (uintptr_t)&fp;
    fp = fixture(argv[1],"rounds.kat");
    field_checks(fp,argv[1]);
    Silent check_io = silent();
    reference(fp,argv[1]);
    done(fp);
    invalid_input();
    failures();
    unheard(check_io);
    REQUIRE(proofs == 11 && refusals == 25 && repeats == 13);
    puts("s8 maximum: 8 further refusals, 1 replay");
    REQUIRE(peak > 0 && peak < 65536);
    printf("s8 components: %u vectors, %u rounds, %u repeated positions, "
           "%u accepted, %u refused\n", vectors, pairs, repeats, proofs, refusals);
    printf("s8 storage: %zu scratch, %zu sampled stack, %d proof, %d random bytes\n",
           allocation, peak, ZK_PROOF_CAP, ZK_RANDOM_CAP);
    return 0;
}
