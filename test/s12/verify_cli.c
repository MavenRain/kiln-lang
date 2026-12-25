/* S12 U3b: the command `langc verify PROOF STATEMENT` with a real proof.
   The run identifier and the blinders are fixed test values. Never use one
   outside this test. Exit 0: all checks passed. Exit 1: a check failed.
   Exit 2: the setup has a fault, and the test has no result. */
#include "../air_case.h"
/* An AIR header has a different `fault`. */
#define fault harness_fault
#include "harness.h"

enum {
    ACTIONS = 2,       /* so that there are 2 different tags */
    FILES = 3,         /* one source and one output for each action */
    AT_RUN = 12,       /* places in the statement, see docs/SESSION.md */
    AT_LENGTH = 44,
    AT_S9 = 48,
    LIMIT_MS = 600000,
    TEXT = 256
};

typedef struct {
    AirStatement s;
    AirTags tags;
    AirSessionDigest id;
    AirInitial root;
} View;

/* One run of `langc verify ROOT`. */
typedef struct {
    const unsigned char *root;
    const Blob *statement;
    const Blob *proof;
} Twin;

static AirStatement s;
static AirWitness w;
static AirOptions o;
static AirReceipt receipt;
static AirTags tags;
static AirBlinders blinders;
static AirInitial main_root, s9_root;
static unsigned char run_id[32];
static Blob wire;     /* the S9 statement */
static Blob good;     /* the session statement */
static Blob proof;    /* its session proof */
static Blob s9_proof; /* an S9 proof of the same plan */
static const Blob nothing;
static int home = -1;
static char workspace[S12_PATH], langc[S12_PATH], record_path[S12_PATH];
static char proof_path[S12_PATH], statement_path[S12_PATH], root_hex[65];
static unsigned checks, failures;

static void clean(void)
{
    static const char *const made[] = {
        "statement", "proof", "input", "record", "run.out", "run.err"
    };
    unsigned i;
    if (home < 0)
        return;
    for (i = 0; i < sizeof(made)/sizeof(*made); ++i)
        entry_remove(home, made[i]);
    close(home);
    home = -1;
    if (rmdir(workspace))
        printf("KEPT %s\n", workspace);
}

/* A setup fault is not a result of a check. */
static void need(int ok, const char *what)
{
    if (ok)
        return;
    clean();
    printf("SETUP FAULT in %s: %s\n", what, fault[0] ? fault : "no more data");
    exit(2);
}

static int judge(const char *name, int ok)
{
    ++checks;
    failures += !ok;
    printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    return ok;
}

static void show(const char *what, const Blob *b)
{
    int n = b->n > 400 ? 400 : (int)b->n;
    printf("  %s, %u bytes: %.*s\n", what, (unsigned)b->n, n, n ? (const char *)b->p : "");
}

static void hex_of(const unsigned char *p, char *out)
{
    unsigned i;
    for (i = 0; i < 32; ++i)
        snprintf(out + 2*i, 3, "%02x", p[i]);
}

static void word_put(unsigned char *p, unsigned v)
{
    unsigned i;
    for (i = 0; i < 4; ++i)
        p[i] = (unsigned char)(v >> 8*i);
}

static unsigned word_get(const unsigned char *p)
{
    return p[0] | (unsigned)p[1] << 8 | (unsigned)p[2] << 16 | (unsigned)p[3] << 24;
}

static int blob_word(Blob *b, unsigned v)
{
    unsigned char le[4];
    word_put(le, v);
    return blob_add(b, le, sizeof(le));
}

static void copy_of(const Blob *from, Blob *out)
{
    need(blob_add(out, from->p, from->n), "copy");
}

static void blob_insert(Blob *b, size_t at, const Blob *more)
{
    size_t old = b->n;
    need(blob_fill(b, 0, more->n), "insert");
    memmove(b->p + at + more->n, b->p + at, old - at);
    memcpy(b->p + at, more->p, more->n);
}

/* The plan */

/* Two actions that read one source. No action has a cache hit. */
static void plan_make(void)
{
    BuildGraph *g = &w.graph;
    unsigned i;
    example(&w, &o, 1);
    memset(o.step, 0, sizeof(o.step));
    memset(w.visits, 0, sizeof(w.visits));
    g->workers = g->worker_cap = g->count = g->capacity = ACTIONS;
    for (i = 0; i < ACTIONS; ++i) {
        BuildRule *rule = g->rule + i;
        if (i)
            memcpy(rule, g->rule, sizeof(*rule));
        snprintf(rule->outputs->path, sizeof(rule->outputs->path), "obj/%u", i);
        rule->cmd.args[1].loc = rule->outputs[0];
        o.step[i].decision = AIR_RUN;
    }
    memcpy(w.visits, "+0+1-0-1", 8);
}

/* Mode 0: each file has the digest of its content. */
static void files_make(void)
{
    unsigned char d[32];
    unsigned i;
    o.mode = AIR_DIGEST;
    for (i = 0; i < FILES; ++i) {
        digest_of(w.file[i].bytes, w.file[i].n, d);
        memcpy(w.file[i].bytes, d, sizeof(d));
        w.file[i].n = sizeof(d);
    }
}

static void tags_make(void)
{
    unsigned i, j;
    tags.count = blinders.count = ACTIONS;
    for (i = 0; i < ACTIONS; ++i) {
        for (j = 0; j < 32; ++j)
            blinders.blind[i].bytes[j] = (unsigned char)(29*j + 71*i + 5);
        air_link_tag(&blinders.blind[i], &receipt.binding[i], &tags.tag[i]);
    }
    need(memcmp(tags.tag[0].bytes, tags.tag[1].bytes, 32) != 0, "two different tags");
}

static void claim_make(void)
{
    unsigned i;
    AirError e;
    plan_make();
    files_make();
    e = air_commit(&w, &o, &s, &receipt);
    need(e == AIR_OK || setup_fault("air_commit", air_error(e)), "plan");
    tags_make();
    need(blob_fill(&wire, 0, AIR_PUBLIC_CAP), "plan");
    e = air_encode(&s, wire.p, wire.n, &wire.n);
    need(e == AIR_OK || setup_fault("air_encode", air_error(e)), "plan");
    for (i = 0; i < 32; ++i)
        run_id[i] = (unsigned char)(0xa0 + 3*i);
}

/* The files */

static int statement_make(Blob *out, const AirInitial *first)
{
    static const unsigned char head[12] = "KILNSES1\1\0\0";
    unsigned i;
    int ok = blob_add(out, head, sizeof(head)) && blob_add(out, run_id, sizeof(run_id))
        && blob_word(out, (unsigned)wire.n) && blob_add(out, wire.p, wire.n)
        && blob_word(out, tags.count);
    for (i = 0; ok && i < tags.count; ++i)
        ok = blob_add(out, tags.tag[i].bytes, 32);
    return ok && blob_word(out, 0) && blob_add(out, first->digest.bytes, 32);
}

static size_t at_count(void) { return AT_S9 + wire.n; }
static size_t at_tag(unsigned i) { return at_count() + 4 + 32*i; }
static size_t at_links(void) { return at_tag(ACTIONS); }
static size_t at_root(void) { return at_links() + 4; }

/* The proof file with the digest of the statement x. */
static void proof_file(Blob *out, const Blob *x, const unsigned char *p, size_t n)
{
    static const unsigned char head[12] = "KILNPRF1\1\0\0";
    unsigned char d[32];
    digest_of(x->p, x->n, d);
    need(blob_add(out, head, sizeof(head)) && blob_add(out, d, sizeof(d))
         && blob_word(out, (unsigned)n) && blob_add(out, p, n), "proof file");
}

static void put(const char *name, const Blob *b)
{
    need(entry_remove(home, name) || setup_fault("cannot remove", name), name);
    need(file_make(home, name, b, 0600), name);
}

/* The digest covers the complete statement with the main root. */
static AirError give(void *context, const AirInitial *first, AirSessionDigest *out)
{
    unsigned *calls = context;
    Blob x = {NULL, 0};
    int ok = statement_make(&x, first);
    ++*calls;
    if (ok)
        digest_of(x.p, x.n, out->digest.bytes);
    blob_free(&x);
    return ok ? AIR_OK : AIR_MEMORY;
}

/* The commands */

/* A usage error writes its text to standard error. Each other reply keeps
   standard error empty. */
static void reply(const char *name, char **argv, int code, const Blob *line)
{
    Outcome r;
    int ok;
    need(command_run(home, argv, NULL, "run", LIMIT_MS, &r), name);
    ok = r.code == code && !r.signal && !r.late && blob_same(&r.out, line)
        && (code == 2 ? r.err.n != 0 : r.err.n == 0);
    if (!judge(name, ok)) {
        printf("  expected exit %d, actual exit %d, signal %d, late %d\n",
               code, r.code, r.signal, r.late);
        show("expected output", line);
        show("actual output", &r.out);
        show("actual error output", &r.err);
    }
    outcome_free(&r);
}

static void refused(const char *name, const Blob *x, const Blob *file,
                    const char *code, const char *detail)
{
    char *argv[5];
    Blob line = {NULL, 0};
    argv[0] = langc;
    argv[1] = "verify";
    argv[2] = proof_path;
    argv[3] = statement_path;
    argv[4] = NULL;
    put("statement", x);
    put("proof", file);
    need(refusal_line(&line, code, detail), name);
    reply(name, argv, 1, &line);
    printf("  %s %s\n", code, detail ? detail : "null");
    blob_free(&line);
}

/* Take TEXT from "langc: TEXT". An accepted proof gives an empty text. */
static int text_take(const Outcome *r, char *out)
{
    static const char head[] = "langc: ";
    size_t h = sizeof(head) - 1, n = r->err.n;
    out[0] = 0;
    if (r->signal || r->late)
        return 0;
    if (r->code == 0)
        return !n && r->out.n == 3 && !memcmp(r->out.p, "ok\n", 3);
    if (r->code != 1 || r->out.n || n < h + 2 || n - h > TEXT)
        return 0;
    if (memcmp(r->err.p, head, h) || r->err.p[n-1] != '\n')
        return 0;
    memcpy(out, r->err.p + h, n - h - 1);
    out[n-h-1] = 0;
    return 1;
}

/* @AIR: start `langc verify ROOT` with the S9 statement of a session
   statement and a proof on standard input. */
static void air_text(const Twin *t, char *out)
{
    char hex[65];
    char *argv[4];
    Blob in = {NULL, 0};
    Outcome r;
    const unsigned char *from = t->statement->p + AT_LENGTH;
    hex_of(t->root, hex);
    argv[0] = langc;
    argv[1] = "verify";
    argv[2] = hex;
    argv[3] = NULL;
    need(blob_add(&in, from, 4 + (size_t)word_get(from))
         && blob_add(&in, t->proof->p, t->proof->n), "input of verify ROOT");
    put("input", &in);
    need(command_run(home, argv, "input", "run", LIMIT_MS, &r), "verify ROOT");
    need(text_take(&r, out) || setup_fault("reply not known", "verify ROOT"), "verify ROOT");
    outcome_free(&r);
    blob_free(&in);
}

/* The direct call */

static int view_of(const Blob *x, View *v)
{
    AirError e = air_decode(x->p + AT_S9, word_get(x->p + AT_LENGTH), &v->s);
    unsigned i;
    memset(&v->tags, 0, sizeof(v->tags));
    v->tags.count = ACTIONS;
    for (i = 0; i < ACTIONS; ++i)
        memcpy(v->tags.tag[i].bytes, x->p + at_tag(i), 32);
    memcpy(v->root.digest.bytes, x->p + at_root(), 32);
    digest_of(x->p, x->n, v->id.digest.bytes);
    return e == AIR_OK ? 1 : setup_fault("air_decode refuses a statement", air_error(e));
}

static AirError direct(const Blob *x, const unsigned char *p, size_t n)
{
    View *v = malloc(sizeof(*v));
    AirError e;
    need(v != NULL, "view");
    need(view_of(x, v), "view");
    e = air_verify_session(&v->s, &v->tags, &v->id, &v->root,
                           n ? p : (const unsigned char *)"", n);
    free(v);
    return e;
}

/* The statement x with these proof bytes and a correct digest. The detail
   is the error of the direct call. */
static void refused_proof(const char *name, const Blob *x, const unsigned char *p, size_t n)
{
    Blob file = {NULL, 0};
    AirError e;
    proof_file(&file, x, p, n);
    if (n > AIR_PROOF_CAP) {
        refused(name, x, &file, "SESSION_LENGTH", NULL);
    } else {
        e = direct(x, p, n);
        if (e == AIR_OK)
            printf("  the direct call accepts\n");
        if (e == AIR_OK)
            judge(name, 0);
        else
            refused(name, x, &file, "SESSION_PROOF", air_error(e));
    }
    blob_free(&file);
}

/* G: a fault in the S9 statement. No proof is necessary. */

/* The place of the decision of step 0. Another value there must come back
   from air_decode in the same step. */
static size_t decision_at(void)
{
    static const unsigned char value[3] = {AIR_HIT, AIR_SKIP, AIR_REPEAT};
    AirStatement *t = malloc(sizeof(*t));
    Blob x = {NULL, 0};
    size_t i, at = 0;
    unsigned k;
    need(t != NULL, "decision");
    copy_of(&wire, &x);
    for (i = 8; !at && i + 8 <= wire.n; ++i)
        for (k = 0; !at && k < 6 && word_get(wire.p + i) == AIR_RUN; ++k) {
            word_put(x.p + i, value[k/2]);
            if (word_get(wire.p + i + 4) != AIR_RUN)
                word_put(x.p + i + 4, k%2);
            if (air_decode(x.p, x.n, t) == AIR_OK
                && t->options.step[0].decision == (AirDecision)value[k/2])
                at = i;
            memcpy(x.p, wire.p, wire.n);
        }
    blob_free(&x);
    free(t);
    need(at || setup_fault("no place found", "decision"), "decision");
    return at;
}

static void open_plan(const char *name, const Blob *x)
{
    char text[TEXT];
    Blob file = {NULL, 0};
    Twin t;
    t.root = x->p + x->n - 32;
    t.statement = x;
    t.proof = &nothing;
    air_text(&t, text);
    need(wrap_proof(x, &file), name);
    if (text[0])
        refused(name, x, &file, "SESSION_PLAN", text);
    else
        judge(name, 0);
    blob_free(&file);
}

static void open_plans(void)
{
    static const unsigned char zero;
    Blob x = {NULL, 0}, one;
    size_t decision = decision_at();
    one.p = (unsigned char *)&zero;
    one.n = 1;
    copy_of(&good, &x);
    word_put(x.p + AT_LENGTH, 0);
    open_plan("S06 length word n = 0", &x);
    memcpy(x.p, good.p, good.n);
    x.p[AT_S9 + 7] = '2';
    open_plan("S07 the S9 statement has a wrong magic", &x);
    word_put(x.p + at_count(), 9);
    open_plan("O05 the S9 statement comes before c", &x);
    memcpy(x.p, good.p, good.n);
    word_put(x.p + AT_S9 + decision, 4);
    open_plan("S08 the S9 statement has decision 4", &x);
    memcpy(x.p, good.p, good.n);
    word_put(x.p + AT_LENGTH, (unsigned)wire.n + 1);
    blob_insert(&x, AT_S9 + wire.n, &one);
    open_plan("S09 the S9 statement has a suffix of one byte", &x);
    blob_free(&x);
}

/* B and C */

static void accepted(void)
{
    char line[512], run[65], session[65];
    unsigned char d[32];
    char *argv[5];
    Blob want = {NULL, 0};
    int n;
    digest_of(good.p, good.n, d);
    hex_of(run_id, run);
    hex_of(d, session);
    n = snprintf(line, sizeof(line),
                 "{\"schema\":\"kiln-verify-v1\",\"result\":\"Accepted\",\"run\":\"%s\","
                 "\"session\":\"%s\",\"record\":\"Unchecked\",\"links\":0}\n", run, session);
    need(n > 0 && (size_t)n < sizeof(line) && blob_add(&want, line, (size_t)n), "line");
    argv[0] = langc;
    argv[1] = "verify";
    argv[2] = proof_path;
    argv[3] = statement_path;
    argv[4] = NULL;
    reply("B accepted, first run", argv, 0, &want);
    reply("B accepted, second run has the same reply", argv, 0, &want);
    blob_free(&want);
}

/* On purpose until unit U5: the command has no record code before that unit,
   so it cannot read or write DIR and gives SESSION_RECORD. */
static void with_record(void)
{
    char *argv[7];
    Blob line = {NULL, 0};
    argv[0] = langc;
    argv[1] = "--record";
    argv[2] = record_path;
    argv[3] = "verify";
    argv[4] = proof_path;
    argv[5] = statement_path;
    argv[6] = NULL;
    need(refusal_line(&line, "SESSION_RECORD", NULL), "line");
    reply("C the good files with --record", argv, 1, &line);
    blob_free(&line);
}

/* D and E */

static void changed(const char *what, const Blob *x)
{
    char name[128];
    Blob file = {NULL, 0};
    need(!blob_same(x, &good), what);
    proof_file(&file, &good, proof.p, proof.n);
    snprintf(name, sizeof(name), "D %s, the old digest", what);
    refused(name, x, &file, "SESSION_STATEMENT", NULL);
    blob_free(&file);
    snprintf(name, sizeof(name), "D %s, the new digest", what);
    refused_proof(name, x, proof.p, proof.n);
}

static void changed_bit(const char *what, size_t at)
{
    Blob x = {NULL, 0};
    copy_of(&good, &x);
    x.p[at] ^= 1;
    changed(what, &x);
    blob_free(&x);
}

static size_t place_of(const ZkDigest *d)
{
    size_t i, at = 0;
    for (i = 8; !at && i + 32 <= wire.n; ++i)
        at = memcmp(wire.p + i, d->bytes, 32) ? 0 : i;
    need(at || setup_fault("no place found", "digest"), "digest");
    return AT_S9 + at;
}

static void statements(void)
{
    Blob x = {NULL, 0};
    changed_bit("run identifier", AT_RUN);
    changed_bit("tag of slot 0", at_tag(0));
    changed_bit("tag of slot 1", at_tag(1));
    changed_bit("main root", at_root());
    changed_bit("output digest", place_of(&s.output));
    changed_bit("plan commitment", place_of(&s.plan));
    copy_of(&good, &x);
    memcpy(x.p + at_tag(0), good.p + at_tag(1), 32);
    memcpy(x.p + at_tag(1), good.p + at_tag(0), 32);
    changed("tags exchanged", &x);
    blob_free(&x);
}

/* A link: slot, run identifier, session digest, slot of the maker. */
static void link_added(void)
{
    Blob x = {NULL, 0}, link = {NULL, 0}, file = {NULL, 0};
    copy_of(&good, &x);
    need(blob_word(&link, 0) && blob_fill(&link, 0x5a, 32) && blob_fill(&link, 0xc3, 32)
         && blob_word(&link, 0), "link");
    word_put(x.p + at_links(), 1);
    blob_insert(&x, at_links() + 4, &link);
    proof_file(&file, &x, proof.p, proof.n);
    refused("E a link on slot 0 with no hit", &x, &file, "SESSION_LINK_WRONG", NULL);
    blob_free(&file);
    blob_free(&link);
    blob_free(&x);
}

/* F */

static void proof_bit(const char *name, size_t at)
{
    Blob p = {NULL, 0};
    copy_of(&proof, &p);
    p.p[at] ^= 1;
    refused_proof(name, &good, p.p, p.n);
    blob_free(&p);
}

static void proofs(void)
{
    Blob p = {NULL, 0};
    proof_bit("F one bit of the first byte", 0);
    proof_bit("F one bit of the middle byte", proof.n/2);
    proof_bit("F one bit of the last byte", proof.n - 1);
    copy_of(&proof, &p);
    need(blob_fill(&p, 0, 1), "one byte more");
    refused_proof("F one byte too few", &good, p.p, proof.n - 1);
    refused_proof("F one byte too many", &good, p.p, proof.n + 1);
    refused_proof("F no bytes", &good, p.p, 0);
    memset(p.p, 0, p.n);
    refused_proof("F all bytes zero", &good, p.p, proof.n);
    blob_free(&p);
}

/* G: a fault in the proof. The S9 verifier refuses each session proof for
   its header, so the same bytes do not show the same fault. The twin has
   the same fault in an S9 proof. The note gives the text for the same
   bytes. */
static void open_proof(const char *name, const Blob *x, const Blob *bytes, const Twin *t)
{
    char text[TEXT], same[TEXT], second[128];
    Blob file = {NULL, 0};
    Twin literal;
    AirError e = direct(x, bytes->p, bytes->n);
    literal.root = x->p + at_root();
    literal.statement = x;
    literal.proof = bytes;
    air_text(t, text);
    air_text(&literal, same);
    proof_file(&file, x, bytes->p, bytes->n);
    if (text[0])
        refused(name, x, &file, "SESSION_PROOF", text);
    else
        judge(name, 0);
    snprintf(second, sizeof(second), "%.3s the direct call gives the same name", name);
    if (!judge(second, e != AIR_OK && !strcmp(text, air_error(e))))
        printf("  direct %s, verify ROOT %s\n", air_error(e), text[0] ? text : "ok");
    printf("  NOTE %.3s: verify ROOT with the same bytes gives %s\n", name, same[0] ? same : "ok");
    blob_free(&file);
}

static void open_bytes(void)
{
    Blob p = {NULL, 0}, q = {NULL, 0};
    Twin t;
    t.statement = &good;
    t.root = main_root.digest.bytes;
    t.proof = &nothing;
    open_proof("P10 empty proof", &good, &nothing, &t);
    t.proof = &proof;
    open_proof("P12 an S9 proof in a session proof file", &good, &s9_proof, &t);
    copy_of(&proof, &p);
    copy_of(&s9_proof, &q);
    t.root = s9_root.digest.bytes;
    t.proof = &q;
    p.p[0] = q.p[0] = 0x4c;
    open_proof("P11 altered first byte of the proof", &good, &p, &t);
    p.p[0] = proof.p[0];
    q.p[0] = s9_proof.p[0];
    p.p[p.n-1] ^= 1;
    q.p[q.n-1] ^= 1;
    open_proof("P13 altered last byte of the proof", &good, &p, &t);
    blob_free(&p);
    blob_free(&q);
}

/* An S9 statement has no tag. The twin of P15 has one bit changed in a
   different public digest, the output digest. */
static void open_statements(void)
{
    unsigned char other[32];
    Blob x = {NULL, 0}, y = {NULL, 0};
    Twin t;
    memcpy(other, s9_root.digest.bytes, 32);
    other[0] ^= 1;
    copy_of(&good, &x);
    x.p[at_root()] ^= 1;
    t.root = other;
    t.statement = &good;
    t.proof = &s9_proof;
    open_proof("P14 altered main root, with a correct digest", &x, &proof, &t);
    memcpy(x.p, good.p, good.n);
    x.p[at_tag(0)] ^= 1;
    copy_of(&good, &y);
    y.p[place_of(&s.output)] ^= 1;
    t.root = s9_root.digest.bytes;
    t.statement = &y;
    open_proof("P15 altered link tag, with a correct digest", &x, &proof, &t);
    blob_free(&x);
    blob_free(&y);
}

/* H */

static void usage(void)
{
    static char *argv[8][7] = {
        {langc, "--record", record_path, "verify", root_hex, NULL},
        {langc, "--record", NULL},
        {langc, "--record", record_path, NULL},
        {langc, "--record", "", "verify", proof_path, statement_path, NULL},
        {langc, "--record", record_path, "parse", proof_path, statement_path, NULL},
        {langc, "verify", proof_path, statement_path, "--record", record_path, NULL},
        {langc, "verify", "", statement_path, NULL},
        {langc, "verify", proof_path, "", NULL}
    };
    static const char *const name[8] = {
        "H --record DIR verify ROOT", "H --record alone", "H --record DIR alone",
        "H --record \"\" verify P S", "H --record DIR parse P S",
        "H verify P S --record DIR", "H verify \"\" S", "H verify P \"\""
    };
    unsigned i;
    for (i = 0; i < 8; ++i)
        reply(name[i], argv[i], 2, &nothing);
}

/* The proofs */

static void take(AirProof *from, Blob *out, const char *name, AirError e, time_t start)
{
    need(e == AIR_OK || setup_fault("the prover refuses", air_error(e)), name);
    out->p = from->data;
    out->n = from->n;
    printf("%s: %u bytes, %ld s\n", name, (unsigned)out->n, (long)(time(NULL) - start));
}

static void session_proof(void)
{
    AirProof made = {NULL, 0};
    AirWork work;
    AirError e;
    unsigned calls = 0;
    time_t start = time(NULL);
    e = air_prove_session(&s, &w, &tags, &blinders, give, &calls, &main_root, &made, &work);
    take(&made, &proof, "session proof", e, start);
    need(calls == 1, "one call of the digest function");
    blob_free(&good);
    need(statement_make(&good, &main_root), "statement");
    hex_of(main_root.digest.bytes, root_hex);
    judge("A the direct call accepts the good files",
          direct(&good, proof.p, proof.n) == AIR_OK);
}

static void plain_proof(void)
{
    char text[TEXT];
    AirProof made = {NULL, 0};
    AirWork work;
    AirError e;
    Twin t;
    time_t start = time(NULL);
    e = air_prove(&s, &w, &s9_root, &made, &work);
    take(&made, &s9_proof, "S9 proof", e, start);
    need(s9_proof.n > 8 && !memcmp(s9_proof.p, "KILNSTK1", 8), "magic of the S9 proof");
    t.root = s9_root.digest.bytes;
    t.statement = &good;
    t.proof = &s9_proof;
    air_text(&t, text);
    judge("A verify ROOT accepts the S9 proof", !text[0]);
}

static void place_make(const char *build)
{
    int n = snprintf(workspace, sizeof(workspace), "%s/s12-verify.XXXXXX", build);
    need(path_join(langc, sizeof(langc), build, "langc"), "command");
    need(n > 0 && (size_t)n < sizeof(workspace), "workspace");
    need(mkdtemp(workspace) != NULL || setup_fault("cannot make a directory", build), "workspace");
    home = open(workspace, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    need(home >= 0 || setup_fault("cannot open", workspace), "workspace");
    need(path_join(proof_path, sizeof(proof_path), workspace, "proof")
         && path_join(statement_path, sizeof(statement_path), workspace, "statement")
         && path_join(record_path, sizeof(record_path), workspace, "record"), "workspace");
    need(!mkdirat(home, "record", 0700) || setup_fault("cannot make", "record"), "workspace");
}

static void good_files(void)
{
    Blob file = {NULL, 0};
    proof_file(&file, &good, proof.p, proof.n);
    put("statement", &good);
    put("proof", &file);
    blob_free(&file);
}

int main(int argc, char **argv)
{
    AirInitial blank;
    if (argc != 2) {
        fprintf(stderr, "usage: s12-verify-test BUILD\n");
        return 2;
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    claim_make();
    place_make(argv[1]);
    /* The S9 statement is refused before the root has a use. */
    memset(&blank, 0, sizeof(blank));
    need(statement_make(&good, &blank), "statement");
    open_plans();
    session_proof();
    good_files();
    accepted();
    with_record();
    usage();
    statements();
    link_added();
    proofs();
    plain_proof();
    open_bytes();
    open_statements();
    clean();
    blob_free(&proof);
    blob_free(&s9_proof);
    blob_free(&good);
    blob_free(&wire);
    printf("s12 verify cli: %s (%u checks, %u failures)\n",
           failures ? "FAILED" : "ok", checks, failures);
    return failures != 0;
}
