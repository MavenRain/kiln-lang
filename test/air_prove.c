/* Private tapes and deliberately false polynomial messages exist
   only in this test link. Use public verification for every case. */
#define KILN_AIR_TEST 1
#include "air_case.h"
#include "../src/air_prove.c"

typedef struct {
    size_t left, used;
    uint64_t state;
    unsigned reject;
} Tape;

static int supply(void *arg, unsigned char *p, size_t n)
{
    Tape *t = arg;
    size_t i;
    if (t->left < n)
        return 0;
    t->left -= n;
    t->used += n;
    for (i = 0; i < n; ++i) {
        if (!(i%8)) {
            t->state ^= t->state << 13;
            t->state ^= t->state >> 7;
            t->state ^= t->state << 17;
        }
        p[i] = t->reject ? 255 : t->state >> (8*(i%8));
    }
    if (t->reject)
        --t->reject;
    return 1;
}

static AirStatement s;
static AirWitness w;
static AirOptions o;
static AirReceipt result;
static AirInitial root;
static AirProof proof;
static AirWork work;

static void test_transform(void)
{
    unsigned j;
    ZkFp a[8] = {{4},{3},{2},{1}}, basis[8], z = {1};
    ZkFp step = zk_pow((ZkFp){7}, (ZK_PRIME-1)/8);
    for (j = 0; j < 8; ++j) {
        basis[j] = z;
        z = zk_fmul(z, step);
    }
    transform(a, 8, basis, 8, 0);
    EXPECT(a[0].v == 10 && a[4].v == 2);
    for (j = 0; j < 8; ++j) {
        ZkFp t = basis[j], v = {1};
        unsigned i;
        for (i = 2; i <= 4; ++i)
            v = zk_fadd(zk_fmul(v,t), (ZkFp){i});
        EXPECT(a[j].v == v.v);
    }
    transform(a, 8, basis, 8, 1);
    for (j = 0; j < 8; ++j)
        EXPECT(a[j].v == (j < 4 ? 4-j : 0));
}

static AirError attempt(Tape *t)
{
    AirSource src = {0};
    src.test_read = supply;
    src.context = t;
    return prove_with(&s, &w, &root, &proof, &work, &src);
}

static void unchanged(void)
{
    EXPECT(!proof.data && !proof.n && !work.leaves && root.digest.bytes[0] == 123);
}

static void coins(void)
{
    AirSource missing = {0};
    Tape short_tape = {7, 0, 1, 0};
    Tape rejected = {128, 0, 2, 16};
    Tape last = {7422975, 0, 3, 0};
    Tape full = {7422976, 0, 3, 0};
    unsigned char old;
    size_t i;
    example(&w, &o, 0);
    EXPECT(air_commit(&w, &o, &s, &result) == AIR_OK);
    root.digest.bytes[0] = 123;
    EXPECT(prove_with(&s, &w, &root, &proof, &work, &missing) == AIR_ENTROPY);
    unchanged();
    EXPECT(attempt(&short_tape) == AIR_ENTROPY);
    unchanged();
    EXPECT(attempt(&rejected) == AIR_ENTROPY && rejected.left == 0);
    unchanged();
    EXPECT(attempt(&last) == AIR_ENTROPY);
    unchanged();
    EXPECT(attempt(&full) == AIR_OK && full.left == 0);
    EXPECT(proof.n == 6975856 && work.entropy == 7422976);
    EXPECT(work.leaves == 16368 && work.openings == 1664 && work.folds == 4088);
    EXPECT(work.checks == 2048 && work.identities == 2048*6217);
    EXPECT(work.transforms == 7744);
    EXPECT(air_verify(&s, &root, proof.data, proof.n) == AIR_OK);
    EXPECT(air_verify(&s, &root, proof.data, proof.n) == AIR_OK);
    for (i = 0; i < 32; ++i) {
        proof.data[i] ^= 1;
        EXPECT(air_verify(&s, &root, proof.data, proof.n) == AIR_HEADER);
        proof.data[i] ^= 1;
    }
    for (i = 32; i < 352; i += 32) {
        proof.data[i] ^= 1;
        EXPECT(air_verify(&s, &root, proof.data, proof.n) == AIR_PATH);
        proof.data[i] ^= 1;
    }
    old = proof.data[proof.n-1];
    proof.data[proof.n-1] ^= 1;
    EXPECT(air_verify(&s, &root, proof.data, proof.n) == AIR_PATH);
    proof.data[proof.n-1] = old;
    root.digest.bytes[31] ^= 1;
    EXPECT(air_verify(&s, &root, proof.data, proof.n) == AIR_PATH);
    root.digest.bytes[31] ^= 1;
    free(proof.data);
    proof = (AirProof){0};
    puts("s9 tapes: ok (missing, short, rejected, last byte, exact, replay and 44 mutations)");
}

typedef enum { WRONG_KEY, FALSE_HIT, EARLY, WRONG_OUTPUT, FIRST_FOLD, LAST_VALUE } Change;
typedef struct {
    Change change;
    unsigned first_row;
    const char *digest, *binding, *output, *statement;
    AirError lookup, division, refusal;
} Fault;

static const Fault faults[] = {
    {WRONG_KEY, 2047,
     "b60a4623b209e6611d60958c7db9da3e7c5a54309c46bbebf769fd97c1d80b9b",
     "76bd6edf14318fce83319fcf050353540f324f213ef5cd5b5fde283d92a9283b",
     "b00764d2295262e79e1896eaedc0de4c1a09199a5a5a7a640a2bc2c1224b21a9",
     "4f36bc890c5fc3f8d8e099721fb6896e9968f31d2d8f23d12863bc969053071a",
     AIR_BALANCE, AIR_QUOTIENT, AIR_QUOTIENT},
    {FALSE_HIT, 1094, NULL, NULL, NULL,
     "ff025f263cfa9b29a5ac85903250ceb97ce1048ac377e0db99e990ad4808f5bd",
     AIR_OK, AIR_QUOTIENT, AIR_QUOTIENT},
    {EARLY, 1120, NULL, NULL, NULL,
     "e4aad992273c4b85838cc0179e9d112cd077de92411f40bdf70ee1e3fe0dcec1",
     AIR_OK, AIR_QUOTIENT, AIR_QUOTIENT},
    {WRONG_OUTPUT, 2047,
     "98e519e188b7ffd750c9194fbf6bc1207006b345367854bbaf24e0139dd5b44c",
     "ac416fc72d44cb1d38cb9b4fc25fe0d8583bd42d09320e0655e1d9eac7549bca",
     "2d344a7ac7f0a53b5cdc126f8a939f061b9d8b698240516f06d9c905f542a02a",
     "6302271d5c79c53f37d9f602d258a8db7aa23712d02bef29a1b35e9e1cc2165a",
     AIR_BALANCE, AIR_QUOTIENT, AIR_QUOTIENT},
    {FIRST_FOLD, 0, NULL, NULL, NULL,
     "d1b44601109215e20a319f8e13b8171206c888fa92461f988be63a1984b58f35",
     AIR_OK, AIR_OK, AIR_FOLD},
    {LAST_VALUE, 0, NULL, NULL, NULL,
     "d1b44601109215e20a319f8e13b8171206c888fa92461f988be63a1984b58f35",
     AIR_OK, AIR_OK, AIR_FINAL}
};

static ZkDigest fixed_digest(const char *text)
{
    Digest d;
    ZkDigest v;
    EXPECT(strlen(text) == 64);
    strcpy(d.hex, text);
    EXPECT(air_from_hex(&d, &v));
    return v;
}

static void false_trace(Prover *p, const Fault *f)
{
    /* Supply a changed key or a changed file digest at the last
       output binding. Restore the public recipe before any checks.
       The posted binding and output include the changed byte. */
    if (f->digest) {
        unsigned i, offset = f->change == WRONG_KEY ? 4 : 40;
        AirRow *r = p->c.row+p->c.binding[3]-25;
        AirPort saved = r->port[offset];
        ZkDigest v = {{0}};
        EXPECT(r->op == AIR_ABSORB && saved.id && !saved.fixed);
        r->port[offset].value = fixed_digest(f->digest).bytes[0];
        r->port[offset].fixed = 1;
        EXPECT(air_trace(&p->c, &w, p->trace) == AIR_OK);
        r->port[offset] = saved;
        for (i = 0; i < 256; ++i)
            v.bytes[i/8] |= p->trace[p->c.binding[3]].x[i].v << (i%8);
        expect_hash(v, f->binding);
    } else
        EXPECT(air_trace(&p->c, &w, p->trace) == AIR_OK);
}

static void false_fold(Prover *p, const Fault *f)
{
    unsigned i, r = p->c.shape.rounds;
    ZkFp one = {1};
    /* Form the folds from a different low degree word. Open the
       original rows with their original paths after binding all
       new layers and the new constant. */
    if (f->change == FIRST_FOLD)
        for (i = 0; i < p->c.shape.n; ++i)
            p->main[i].x[0] = zk_fadd(p->main[i].x[0], one);
    EXPECT(fold_layers(p) == AIR_OK);
    if (f->change == FIRST_FOLD) {
        for (i = 0; i < p->c.shape.n; ++i)
            p->main[i].x[0] = zk_fsub(p->main[i].x[0], one);
        p->used = 48+32*(r+1);
        EXPECT(openings(p) == AIR_OK);
    } else if (f->change == LAST_VALUE) {
        ZkE last = p->layers[r][0];
        last.a = zk_fadd(last.a, one);
        p->used = 32+32*(r+1);
        zk_encode_e(write_span(p, 16), last);
        p->seal = air_seal(&p->transcript, last);
        EXPECT(openings(p) == AIR_OK);
    }
}

static void fault_proof(const Fault *f)
{
    Prover *p = calloc(1, sizeof(*p));
    Tape tape = {64000000,0,100+f->change,0};
    AirSource source = {0};
    AirFault at = {0};
    ZkE alpha;
    AirError e;
    size_t n;
    unsigned char wire[1024];
    EXPECT(p);
    source.test_read = supply;
    source.context = &tape;
    p->source = &source;
    example(&w, &o, f->change < FIRST_FOLD);
    if (f->change == EARLY)
        strcpy(w.visits, "+0+1-0-1+2-2+3-3");
    if (f->change == FALSE_HIT)
        o.step[0].decision = AIR_HIT;
    EXPECT(air_commit(&w, &o, &s, &result) == AIR_OK);
    if (f->output)
        s.output = fixed_digest(f->output);
    EXPECT(air_encode(&s, wire, sizeof(wire), &n) == AIR_OK);
    expect_hash(zk_raw_hash(wire, (ZkLength){n}), f->statement);
    EXPECT(air_compile(&s, &p->c) == AIR_OK && setup(p));
    false_trace(p, f);
    EXPECT(main_tree(p) == AIR_OK);
    root.digest = p->tree[0].nodes[1];
    EXPECT(air_lookup(&p->c, p->trace, p->pole, p->lookup, &at) == f->lookup);
    e = air_audit(&p->c, p->trace, p->lookup, p->pole, &at);
    EXPECT(e == (f->first_row ? AIR_CONSTRAINT : AIR_OK));
    EXPECT(at.row == f->first_row);
    EXPECT(at.identity == (f->digest ? 6217 : f->change == EARLY ? 6020 :
                           f->change == FALSE_HIT ? 6004 : 0));
    EXPECT(lookup_tree(p) == AIR_OK);
    EXPECT(air_coin(&p->transcript, AIR_ALPHA, 0, &alpha));
    EXPECT(divide_constraints(p, alpha) == f->division);
    /* Only this test continues after a failed division. It commits
       the low six chunks. The verifier must catch the false identity. */
    EXPECT(parts_tree(p) == AIR_OK);
    false_fold(p, f);
    EXPECT(air_verify(&s, &root, p->data, p->used) == f->refusal);
    printf("s9 false %u row %u identity %u bytes %zu %s\n",
           f->change, at.row, at.identity, p->used, air_error(f->refusal));
    fflush(stdout);
    release_prover(p);
}

static void limits(void)
{
    Tape t = {128,0,11,15};
    ZkFp value;
    Prover *p = calloc(1, sizeof(*p));
    AirSource a = {0};
    void *q;
    EXPECT(p);
    a.test_read = supply;
    a.context = &t;
    p->source = &a;
    EXPECT(sample(p, &value) && !t.left && value.v < ZK_PRIME);
    p->allocated = 1280u*1024*1024-1;
    q = space(p, 1, 1);
    EXPECT(q && p->allocated == 1280u*1024*1024);
    EXPECT(!space(p, 1, 1) && !space(p, (size_t)-1, 2));
    free(q);
    release_prover(p);
}

static void changed(const AirWitness *witness, AirOptions options)
{
    AirStatement other;
    AirReceipt private;
    EXPECT(air_commit(witness, &options, &other, &private) == AIR_OK);
    EXPECT(air_verify(&other, &root, proof.data, proof.n) == AIR_PATH);
}

static void changed_claims(void)
{
    AirWitness other = w;
    AirOptions options = o;
    unsigned i;
    other.graph.workers = 1;
    changed(&other, options);
    other = w;
    other.graph.rule[0].cmd.tool.digest.hex[0] = '4';
    changed(&other, options);
    other = w;
    other.graph.rule[0].cmd.env[0].value[0] = 'Q';
    changed(&other, options);
    other = w;
    other.file[0].bytes[0] ^= 1;
    changed(&other, options);
    other = w;
    other.file[1].bytes[0] ^= 1;
    changed(&other, options);
    other = w;
    other.cache[0] = (AirEntry){1, result.snapshot[0], result.binding[0]};
    options.step[0].decision = AIR_HIT;
    changed(&other, options);
    options = o;
    options.force = 1;
    changed(&w, options);
    options = o;
    options.repeat = 1;
    options.step[0].decision = AIR_REPEAT;
    changed(&w, options);
    options = o;
    options.mode = AIR_DIGEST;
    other = w;
    for (i = 0; i < 2; ++i) {
        ZkDigest h = zk_raw_hash(w.file[i].bytes, (ZkLength){w.file[i].n});
        other.file[i].n = 32;
        memcpy(other.file[i].bytes, &h, 32);
    }
    changed(&other, options);
    puts("s9 public changes: ok (9 re-encoded claims, including tool, k, secret, O and mode)");
}

static void size_case(unsigned count, unsigned used, unsigned m, size_t n,
                      size_t expected, const char *statement)
{
    Tape t = {64000000,0,50+count,0};
    AirShape shape;
    unsigned i;
    unsigned char buf[1024];
    size_t size, j;
    example(&w, &o, 1);
    w.graph.count = w.graph.capacity = count;
    if (count == 1)
        w.file[1] = w.file[2];
    w.visits[4*count] = 0;
    if (count == 2)
        strcpy(w.visits, "+0-0+1-1");
    for (i = count; i < 4; ++i)
        o.step[i].decision = AIR_SKIP;
    EXPECT(air_commit(&w, &o, &s, &result) == AIR_OK);
    EXPECT(air_encode(&s, buf, sizeof(buf), &size) == AIR_OK && size == n);
    expect_hash(zk_raw_hash(buf, (ZkLength){size}), statement);
    EXPECT(air_shape(&s, &shape) == AIR_OK && shape.m == m && shape.used == used);
    EXPECT(attempt(&t) == AIR_OK && proof.n == expected);
    EXPECT(work.entropy == m*3113*8 + (64*m-16)*64);
    EXPECT(air_verify(&s, &root, proof.data, proof.n) == AIR_OK);
    if (count == 1)
        changed_claims();
    /* For each authenticated field on the first query, replace the
       first residue by p. It must fail before its path is compared. */
    j = 48+32*(shape.rounds+1);
    for (i = 0; i < 10+2*(shape.rounds-1); ++i) {
        unsigned height = i < 10 ? shape.h : shape.h-1-(i-10)/2;
        unsigned width = i < 4 ? 22600 : i < 8 ? 2192 : i < 10 ? 112 : 16;
        unsigned char *v = proof.data+j+64;
        memcpy(buf, v, 8);
        zk_word(v, 1);
        zk_word(v+4, UINT32_MAX);
        EXPECT(air_verify(&s, &root, proof.data, proof.n) == AIR_RESIDUE);
        memcpy(v, buf, 8);
        j += 64+width+32*height;
    }
    printf("s9 size %u used %u bytes %zu residues %u\n", m, used, expected, i);
    free(proof.data);
    proof = (AirProof){0};
}

int main(int argc, char **argv)
{
    unsigned i;
    test_transform();
    coins();
    limits();
    size_case(1, 457, 512, 413, 7055760,
              "a3414aea667273db4adae8970a78603b9dd09d141b6b82a2564dd61b6b638a98");
    size_case(2, 724, 1024, 612, 7139760,
              "53305354be609a918fde78fc6ef2b5820debc696c9fe74fcaaea6c8a7d743186");
    if (argc == 2 && !strcmp(argv[1], "sizes"))
        return 0;
    EXPECT(argc == 1);
    for (i = 0; i < sizeof(faults)/sizeof(faults[0]); ++i)
        fault_proof(&faults[i]);
    puts("s9 false: ok (4 false traces, 1 false fold, 1 false final, authenticated paths)");
    return 0;
}
