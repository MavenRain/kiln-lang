/* S12 U3a: a session proof that the prover makes and the verifier accepts.
   This test is older than the code. The blinders and the tapes are fixed
   test values. Never use one outside this test. Each proof has a tape of
   its own, so that no mask and no salt is used two times. */
#define KILN_AIR_TEST 1
#include "../air_case.h"
#include "../../src/air_prove.c"
#include <time.h>

/* SHA3-256 of the S9 proof of the smallest plan before the session code. */
static const char pinned[] = "2c785a2d670a529e9d79d8f37ccbd10c68186499cf175260e4f890df5e62e88c";

typedef struct { uint64_t state; } Tape;
typedef struct { AirInitial root; AirProof proof; AirWork work; } Made;
typedef struct { unsigned calls; AirInitial root; AirError answer; } Caller;
typedef struct {
    AirTags tags;
    AirSessionDigest id;
    AirInitial root;
    const unsigned char *data;
    size_t n;
} Claim;

static AirStatement s;
static AirWitness w;
static AirOptions o;
static AirReceipt receipt;
static AirCircuit *c;
static AirTags tags;
static AirBlinders links;
static Claim honest;
static unsigned checks, failures;

static int expect(int ok, const char *text)
{
    ++checks;
    failures += !ok;
    if (!ok)
        printf("FAILED: %s\n", text);
    return ok;
}

static int finish(void)
{
    printf("s12 air proof: %s (%u checks, %u failures)\n",
           failures ? "FAILED" : "ok", checks, failures);
    return failures != 0;
}

/* The later checks have no meaning after this failure. */
static void must(int ok, const char *text)
{
    if (!expect(ok, text))
        exit(finish());
}

static int supply(void *arg, unsigned char *p, size_t n)
{
    Tape *t = arg;
    size_t i;
    for (i = 0; i < n; ++i) {
        if (!(i%8)) {
            t->state ^= t->state << 13;
            t->state ^= t->state >> 7;
            t->state ^= t->state << 17;
        }
        p[i] = t->state >> (8*(i%8));
    }
    return 1;
}

/* A digest that covers the main root, as the contract demands. */
static void digest_of(const AirInitial *root, AirSessionDigest *out)
{
    unsigned char m[36];
    memcpy(m, "TEST", 4);
    memcpy(m+4, root->digest.bytes, 32);
    out->digest = zk_raw_hash(m, (ZkLength){sizeof(m)});
}

static AirError give(void *context, const AirInitial *first, AirSessionDigest *out)
{
    Caller *k = context;
    ++k->calls;
    k->root = *first;
    digest_of(first, out);
    return k->answer;
}

/* n actions that read one source. */
static void fan(unsigned n)
{
    BuildGraph *g = &w.graph;
    unsigned i;
    example(&w, &o, 1);
    memset(o.step, 0, sizeof(o.step));
    memset(w.visits, 0, sizeof(w.visits));
    g->workers = g->worker_cap = g->count = g->capacity = n;
    for (i = 0; i < n; ++i) {
        BuildRule *rule = g->rule+i;
        *rule = g->rule[0];
        snprintf(rule->outputs->path, sizeof(rule->outputs->path), "obj/%u", i);
        rule->cmd.args[1].loc = rule->outputs[0];
        o.step[i].decision = AIR_RUN;
    }
    for (i = 0; i < 2*n; ++i) {
        w.visits[2*i] = i < n ? '+' : '-';
        w.visits[2*i+1] = '0' + i%n;
    }
}

/* A session statement has mode 0. Every action here has its own key. */
static void prepare(unsigned count, unsigned files)
{
    unsigned i, j;
    o.mode = AIR_DIGEST;
    for (i = 0; i < files; ++i) {
        ZkDigest d = zk_raw_hash(w.file[i].bytes, (ZkLength){w.file[i].n});
        memcpy(w.file[i].bytes, d.bytes, 32);
        w.file[i].n = 32;
    }
    must(air_commit(&w, &o, &s, &receipt) == AIR_OK, "setup: air_commit");
    memset(&tags, 0, sizeof(tags));
    memset(&links, 0, sizeof(links));
    tags.count = links.count = count;
    for (i = 0; i < count; ++i) {
        for (j = 0; j < 32; ++j)
            links.blind[i].bytes[j] = (unsigned char)(31*j + 67*i + 9);
        air_link_tag(&links.blind[i], &receipt.binding[i], &tags.tag[i]);
    }
}

static AirError verdict(const Claim *x)
{
    return air_verify_session(&s, &x->tags, &x->id, &x->root, x->data, x->n);
}

static void refused(const char *text, const Claim *x, AirError want)
{
    AirError good = verdict(&honest), got = verdict(x);
    printf("  %s: %s\n", text, air_error(got));
    expect(good == AIR_OK, "the unchanged input is accepted");
    expect(got == want, text);
}

static void took(const char *text, const Made *m, time_t from)
{
    printf("%s: %lu bytes, %lu random bytes, %ld s\n", text, (unsigned long)m->proof.n,
           (unsigned long)m->work.entropy, (long)(time(NULL)-from));
}

/* One session proof, accepted. The digest comes from the root of the result. */
static void accept(const char *text, const Made *m, const Caller *k, size_t length)
{
    printf("  %s: %u calls of the digest function\n", text, k->calls);
    honest.tags = tags;
    honest.root = m->root;
    honest.data = m->proof.data;
    honest.n = m->proof.n;
    digest_of(&m->root, &honest.id);
    must(verdict(&honest) == AIR_OK, "1: the session verifier accepts the proof");
    expect(m->proof.n == length && c->shape.bytes == length, "1: the length is that of S9");
    expect(k->calls == 1, "2: one call of the digest function");
    expect(!memcmp(&k->root, &m->root, sizeof(m->root)), "2: the function gets the public root");
}

static void refusals(unsigned char *bad)
{
    static const char *const place[] = {"start", "middle", "end"};
    const AirError byte[] = {AIR_HEADER, AIR_PATH, AIR_PATH};
    const size_t n = honest.n, at[] = {0, n/2, n-1};
    unsigned i;
    Claim x = honest;
    x.id.digest.bytes[13] ^= 4;
    refused("3: one bit of the session digest", &x, AIR_PATH);
    x = honest;
    x.tags.tag[0].bytes[31] ^= 128;
    refused("3: one bit of the tag", &x, AIR_QUOTIENT);
    x = honest;
    x.root.digest.bytes[0] ^= 1;
    refused("3: one bit of the main root", &x, AIR_PATH);
    x = honest;
    x.tags.count = 0;
    refused("3: tag count 0", &x, AIR_PLAN);
    x.tags.count = 2;
    refused("3: tag count 2", &x, AIR_PLAN);
    x = honest;
    memcpy(bad, honest.data, n);
    bad[n] = 0;
    x.data = bad;
    for (i = 0; i < 3; ++i) {
        printf("  %s of the proof:\n", place[i]);
        bad[at[i]] ^= 1;
        refused("3: one byte of the proof", &x, byte[i]);
        bad[at[i]] ^= 1;
    }
    x.n = n-1;
    refused("3: one byte less", &x, AIR_LENGTH);
    x.n = n+1;
    refused("3: one byte more", &x, AIR_LENGTH);
}

/* With the header of the other kind, only the transcript is different. */
static void crossed(const Made *old, const Made *new, unsigned char *bad)
{
    AirError e;
    Claim x = honest;
    must(air_verify(&s, &old->root, old->proof.data, old->proof.n) == AIR_OK,
         "4: the S9 verifier accepts the S9 proof");
    e = air_verify(&s, &new->root, new->proof.data, new->proof.n);
    printf("  4: S9 verifier, session proof: %s\n", air_error(e));
    expect(e == AIR_HEADER, "4: the S9 verifier refuses the session proof");
    memcpy(bad, new->proof.data, new->proof.n);
    memcpy(bad, old->proof.data, AIR_HEADER_BYTES);
    e = air_verify(&s, &new->root, bad, new->proof.n);
    printf("  4: S9 verifier, session proof with the S9 header: %s\n", air_error(e));
    expect(e == AIR_PATH, "4: the S9 header does not help the session proof");
    x.root = old->root;
    digest_of(&x.root, &x.id);
    x.data = old->proof.data;
    refused("4: session verifier, S9 proof", &x, AIR_HEADER);
    memcpy(bad, old->proof.data, old->proof.n);
    memcpy(bad, new->proof.data, AIR_HEADER_BYTES);
    x.data = bad;
    refused("4: session verifier, S9 proof with the session header", &x, AIR_PATH);
}

/* The public prover gives an error, and all its results stay the same. */
static void no_proof(const char *text, const AirBlinders *l, AirError answer,
                     unsigned calls, AirError want)
{
    Made m, before;
    Caller k = {0};
    AirError e;
    memset(&m, 0, sizeof(m));
    m.root.digest.bytes[0] = 123;
    before = m;
    k.answer = answer;
    e = air_prove_session(&s, &w, &tags, l, give, &k, &m.root, &m.proof, &m.work);
    printf("  %s: %s, %u calls\n", text, air_error(e), k.calls);
    expect(e == want && k.calls == calls, text);
    expect(!memcmp(&m, &before, sizeof(m)), "no proof bytes and no result after an error");
    free(m.proof.data);
}

static void prover_errors(void)
{
    AirBlinders l = links;
    must(verdict(&honest) == AIR_OK, "5: the unchanged input gives a good proof");
    l.count = 0;
    no_proof("5: blinder count 0", &l, AIR_OK, 0, AIR_PLAN);
    l.count = 2;
    no_proof("5: blinder count 2", &l, AIR_OK, 0, AIR_PLAN);
    no_proof("5: no blinders", NULL, AIR_OK, 0, AIR_PLAN);
    no_proof("6: error of the digest function", &links, AIR_FORMAT, 1, AIR_FORMAT);
}

/* S9 has room for this plan: 8 actions with two outputs each, 1913 rows. The
   rows of the tags pass the limit. With one output each they do not. */
static void too_many_rows(void)
{
    const unsigned n = BUILD_SLOTS;
    unsigned i, used;
    AirError e;
    Claim x = honest;
    fan(n);
    for (i = 0; i < n; ++i) {
        BuildRule *rule = w.graph.rule+i;
        rule->count = 2;
        rule->outputs[1] = rule->outputs[0];
        snprintf(rule->outputs[1].path, sizeof(rule->outputs[1].path), "out/%u", i);
        rule->cmd.argc = 3;
        rule->cmd.args[2] = rule->cmd.args[1];
        rule->cmd.args[2].loc = rule->outputs[1];
    }
    prepare(n, 1+2*n);
    e = air_compile(&s, c);
    used = e ? 0 : c->shape.used;
    printf("  7: %u actions, %u S9 rows, %s\n", n, used, air_error(e));
    must(e == AIR_OK && used + (n+3)/4 + 26*n > AIR_ROWS_MAX, "7: a plan that only S9 permits");
    x.tags = tags;
    e = verdict(&x);
    printf("  7: session verifier, too many rows: %s\n", air_error(e));
    expect(e == AIR_LIMIT, "7: the session verifier gives the limit");
    no_proof("7: too many rows", &links, AIR_OK, 0, AIR_LIMIT);
}

int main(void)
{
    Made old = {0}, new = {0}, big = {0};
    Tape one = {3}, two = {0x9e3779b97f4a7c15};
    AirSource source = {0};
    AirSession session = {0};
    Caller k = {0};
    ZkDigest d;
    char text[65];
    unsigned char *bad = malloc(AIR_PROOF_CAP+1);
    unsigned i;
    time_t from;
    setvbuf(stdout, NULL, _IOLBF, 0);
    c = malloc(sizeof(*c));
    must(c && bad, "setup: memory");
    fan(1);
    prepare(1, 2);
    must(air_compile_session(&s, &tags, c) == AIR_OK && c->shape.used == 484 &&
         c->shape.m == 512, "setup: 484 rows, 512 padded");
    source.test_read = supply;
    source.context = &one;
    from = time(NULL);
    must(prove_with(&s, &w, &old.root, &old.proof, &old.work, &source) == AIR_OK, "8: S9 proof");
    took("S9 proof, 1 action", &old, from);
    d = zk_raw_hash(old.proof.data, (ZkLength){old.proof.n});
    for (i = 0; i < 32; ++i)
        sprintf(text+2*i, "%02x", d.bytes[i]);
    printf("  8: SHA3-256 of the S9 proof: %s\n", text);
    expect(old.proof.n == 7055760 && !strcmp(text, pinned), "8: the S9 bytes are the pinned bytes");
    session.tags = &tags;
    session.links = &links;
    session.digest = give;
    session.context = &k;
    source.context = &two;
    from = time(NULL);
    must(prove_session(&s, &w, &session, &new.root, &new.proof, &new.work, &source) == AIR_OK,
         "1: session proof");
    took("session proof, 1 action", &new, from);
    accept("1 action", &new, &k, 7055760);
    refusals(bad);
    crossed(&old, &new, bad);
    prover_errors();
    free(old.proof.data);
    free(new.proof.data);
    example(&w, &o, 1);
    prepare(4, 6);
    must(air_compile_session(&s, &tags, c) == AIR_OK && c->shape.used == 1232 &&
         c->shape.m == 2048, "setup: 1232 rows, 2048 padded");
    k = (Caller){0};
    from = time(NULL);
    must(air_prove_session(&s, &w, &tags, &links, give, &k, &big.root, &big.proof, &big.work)
         == AIR_OK, "1: session proof of the diamond");
    took("session proof, diamond", &big, from);
    accept("diamond", &big, &k, 7227856);
    too_many_rows();
    free(big.proof.data);
    free(bad);
    free(c);
    return finish();
}
