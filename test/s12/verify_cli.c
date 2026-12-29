/* S12 U3b: the command `langc verify PROOF STATEMENT` with a real proof, and U6: the
   same check by the MCP tool of `langc --record DIR mcp`, and U7: by HTTP with `langc --record DIR serve 0`.
   The run identifier and the blinders are fixed test values. Never use one
   outside this test. Exit 0: all checks passed. Exit 1: a check failed.
   Exit 2: the setup has a fault, and the test has no result. */
#include "../air_case.h"
/* An AIR header has a different `fault`. */
#define fault harness_fault
#include "harness.h"
#include "client.h"
#include <poll.h>

enum {
    ACTIONS = 2,       /* so that there are 2 different tags */
    FILES = 3,         /* one source and one output for each action */
    AT_RUN = 12,       /* places in the statement, see docs/SESSION.md */
    AT_LENGTH = 44,
    AT_S9 = 48,
    LIMIT_MS = 600000,
    TEXT = 256,
    RECORD_SLOTS = 8,  /* an accepted record, see docs/SESSION.md */
    RECORD_BYTES = 392,
    AT_DECISION = 72,
    STOP_TRIES = 3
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

/* A command that runs. The pid is 0 if there is no child to wait for. */
typedef struct {
    pid_t pid;
    const char *out, *err;
    struct timespec from;
} Started;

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
static char *verify_argv[] = {langc, "verify", proof_path, statement_path, NULL};
static char *record_argv[] = {
    langc, "--record", record_path, "verify", proof_path, statement_path, NULL
};
static char *mcp_argv[] = {langc, "--record", record_path, "mcp", NULL};
static Started started[2]; /* the commands of C5, C8 and X24, so that clean can stop them */
static Server server;      /* the server of Z1 and Z2, so that clean can stop it */
static unsigned checks, failures;

/* Stop a child that has no wait yet, and its process group. Then wait for it. */
static pid_t child_stop(pid_t pid, int *status)
{
    pid_t got;
    kill(-pid, SIGKILL);
    kill(pid, SIGKILL);
    do {
        got = waitpid(pid, status, 0);
    } while (got < 0 && errno == EINTR);
    return got;
}

/* Remove each name in DIR, then DIR. An absent DIR is correct. */
static int record_remove(void)
{
    DIR *d = opendir(record_path);
    const char *name;
    int ok = 1;
    while (d && (name = next_name(d, &ok)))
        ok = entry_remove(dirfd(d), name) && ok;
    if (d)
        ok = !closedir(d) && ok;
    return entry_remove(home, "record") && ok;
}

/* After a setup fault a command can still run. It must end before its files go. */
static void clean(void)
{
    static const char *const made[] = {
        "statement", "proof", "input", "run.out", "run.err", "two.out", "two.err"
    };
    unsigned i;
    if (home < 0)
        return;
    for (i = 0; i < sizeof(started)/sizeof(*started); ++i)
        if (started[i].pid > 0)
            child_stop(started[i].pid, NULL);
    if (server.pid > 0)
        child_stop(server.pid, NULL);
    record_remove();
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
    int n = b->n > 1200 ? 1200 : (int)b->n;     /* two replies of the MCP tool */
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

static void good_files(void)
{
    Blob file = {NULL, 0};
    proof_file(&file, &good, proof.p, proof.n);
    put("statement", &good);
    put("proof", &file);
    blob_free(&file);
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
static int outcome_good(const Outcome *r, int code, const Blob *line)
{
    return r->code == code && !r->signal && !r->late && blob_same(&r->out, line)
        && (code == 2 ? r->err.n != 0 : r->err.n == 0);
}

static void outcome_show(const Outcome *r, int code, const Blob *line)
{
    printf("  expected exit %d, actual exit %d, signal %d, late %d\n",
           code, r->code, r->signal, r->late);
    show("expected output", line);
    show("actual output", &r->out);
    show("actual error output", &r->err);
}

/* IN is a file in home, or NULL for no input. */
static void reply_to(const char *name, char **argv, const char *in, int code, const Blob *line)
{
    Outcome r;
    need(command_run(home, argv, in, "run", LIMIT_MS, &r), name);
    if (!judge(name, outcome_good(&r, code, line)))
        outcome_show(&r, code, line);
    outcome_free(&r);
}

static void reply(const char *name, char **argv, int code, const Blob *line)
{
    reply_to(name, argv, NULL, code, line);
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

/* B */

/* The reply to the good files. */
static void accepted_line(Blob *out, const char *word)
{
    char line[512], run[65], session[65];
    unsigned char d[32];
    int n;
    digest_of(good.p, good.n, d);
    hex_of(run_id, run);
    hex_of(d, session);
    n = snprintf(line, sizeof(line),
                 "{\"schema\":\"kiln-verify-v1\",\"result\":\"Accepted\",\"run\":\"%s\","
                 "\"session\":\"%s\",\"record\":\"%s\",\"links\":0}\n", run, session, word);
    need(n > 0 && (size_t)n < sizeof(line) && blob_add(out, line, (size_t)n), "line");
}

static void accepted(void)
{
    Blob want = {NULL, 0};
    accepted_line(&want, "Unchecked");
    reply("B accepted, first run", verify_argv, 0, &want);
    reply("B accepted, second run has the same reply", verify_argv, 0, &want);
    blob_free(&want);
}

/* C: the good files with --record DIR */

static Blob first_use, replay, record; /* the two replies and the record */
static char run_name[65];              /* the name of the record in DIR */

/* Each action ran one time, which is decision 2. Each one is a representative,
   so the tag of a slot is that of the statement. */
static void record_make(void)
{
    unsigned char d[32];
    unsigned i;
    int ok;
    hex_of(run_id, run_name);
    digest_of(good.p, good.n, d);
    ok = blob_add(&record, "KILNUSE1", 8) && blob_add(&record, run_id, sizeof(run_id))
        && blob_add(&record, d, sizeof(d));
    for (i = 0; ok && i < RECORD_SLOTS; ++i)
        ok = blob_word(&record, i < ACTIONS ? 2 : 0);
    for (i = 0; ok && i < ACTIONS; ++i)
        ok = blob_add(&record, tags.tag[i].bytes, 32);
    need(ok && blob_fill(&record, 0, 32*(RECORD_SLOTS - ACTIONS)), "record");
    digest_of(record.p, record.n, d);
    need(blob_add(&record, d, sizeof(d)) && record.n == RECORD_BYTES, "record");
}

static void record_new(void)
{
    need((record_remove() && !mkdirat(home, "record", 0700))
         || setup_fault("cannot make a new directory", "record"), "record");
}

/* DIR has a file with the name of the run and these bytes, and no other name.
   Without bytes DIR is empty. */
static int record_matches(const Blob *bytes, char *why, size_t size)
{
    DirFile want = {run_name, bytes, 0600};
    return dir_same(record_path, &want, bytes ? 1 : 0, why, size);
}

static void dir_holds(const char *name, const Blob *bytes)
{
    char why[TEXT];
    if (!judge(name, record_matches(bytes, why, sizeof(why))))
        printf("  %s\n", why);
}

/* C1 to C3. The result is the time of C1 in milliseconds. */
static long record_used(void)
{
    struct timespec from;
    long ms;
    Blob line = {NULL, 0};
    record_new();
    clock_gettime(CLOCK_MONOTONIC, &from);
    reply("C1 the first use of the identifier", record_argv, 0, &first_use);
    ms = elapsed_ms(&from);
    dir_holds("C1 DIR has only the record", &record);
    reply("C2 the same command again", record_argv, 1, &replay);
    dir_holds("C2 the record is not changed", &record);
    accepted_line(&line, "Unchecked");
    reply("C3 the good files with no --record after C1", verify_argv, 0, &line);
    dir_holds("C3 the record is not changed", &record);
    blob_free(&line);
    return ms;
}

/* Add one call of the MCP tool with the good statement and a proof file. */
static void call_add(Blob *out, const char *id, const Blob *file)
{
    Blob x = {NULL, 0}, p = {NULL, 0};
    need(base64_add(&x, &good) && base64_add(&p, file) && call_line(out, id, &x, &p)
         && text_add(out, "\n"), "call");
    blob_free(&x);
    blob_free(&p);
}

/* Add the MCP reply for the LINE of the command. Without its LF the line is the structured
   content, and it is the text item as a JSON string. */
static void result_add(Blob *out, const char *id, const Blob *line, int refusal)
{
    size_t i, n = line->n - 1;
    int ok = text_add(out, "{\"jsonrpc\":\"2.0\",\"id\":") && text_add(out, id)
        && text_add(out, ",\"result\":{\"resultType\":\"complete\","
                         "\"content\":[{\"type\":\"text\",\"text\":\"");
    for (i = 0; ok && i < n; ++i)
        ok = (line->p[i] != '"' || text_add(out, "\\")) && blob_add(out, line->p + i, 1);
    need(ok && text_add(out, "\"}],\"structuredContent\":") && blob_add(out, line->p, n)
         && text_add(out, refusal ? ",\"isError\":true}}\n" : ",\"isError\":false}}\n"), "result");
}

/* One MCP process gets the calls in IN and then the end of its input. */
static void reply_by_mcp(const char *name, const Blob *in, const Blob *want)
{
    put("input", in);
    reply_to(name, mcp_argv, "input", 0, want);
}

/* C4 and M03 */
static void false_proof(void)
{
    Blob p = {NULL, 0}, file = {NULL, 0}, line = {NULL, 0}, in = {NULL, 0}, want = {NULL, 0};
    copy_of(&proof, &p);
    p.p[p.n/2] ^= 1;
    proof_file(&file, &good, p.p, p.n);
    need(refusal_line(&line, "SESSION_PROOF", air_error(direct(&good, p.p, p.n))), "line");
    record_new();
    put("proof", &file);
    reply("C4 one changed bit in the proof", record_argv, 1, &line);
    dir_holds("C4 a false proof makes no record", NULL);
    call_add(&in, "3", &file);
    result_add(&want, "3", &line, 1);
    reply_by_mcp("M03 the same proof by MCP", &in, &want);
    dir_holds("M03 a false proof by MCP makes no record", NULL);
    good_files();
    reply("C4 the good proof after the false one", record_argv, 0, &first_use);
    dir_holds("C4 DIR has only the record", &record);
    blob_free(&p);
    blob_free(&file);
    blob_free(&line);
    blob_free(&in);
    blob_free(&want);
}

/* C is a place in `started`. It gets a pid only after a good fork, because clean
   sends a signal to that pid. IN is as in command_child. */
static void command_start(Started *c, char **argv, const char *in, const char *out, const char *err)
{
    pid_t pid;
    clock_gettime(CLOCK_MONOTONIC, &c->from);
    pid = fork();
    need(pid >= 0 || setup_fault("cannot fork", out), "start");
    if (!pid)
        command_child(home, argv, in, out, err);
    c->pid = pid;
    c->out = out;
    c->err = err;
    setpgid(pid, pid);
}

/* Check for an exit before applying the time limit, as in command_run.
   Collect the status and both streams once, when the child ends. */
static int command_running(Started *c, Outcome *r)
{
    int status = 0;
    pid_t got, pid = c->pid;
    if (!pid)
        return 0;
    do {
        got = waitpid(pid, &status, WNOHANG);
    } while (got < 0 && errno == EINTR);
    if (!got && elapsed_ms(&c->from) <= LIMIT_MS)
        return 1;
    memset(r, 0, sizeof(*r));
    if (!got) {
        r->late = 1;
        got = child_stop(pid, &status);
    }
    c->pid = 0;
    need(got == pid || setup_fault("cannot wait", c->out), "end");
    r->code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    r->signal = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
    need((r->code != 126 && r->code != 127)
         || setup_fault("the command did not start", c->out), "end");
    need(file_read(home, c->out, &r->out) && file_read(home, c->err, &r->err), "end");
    need((entry_remove(home, c->out) && entry_remove(home, c->err))
         || setup_fault("cannot remove", c->out), "end");
    return 0;
}

/* Poll both children on each pass. In C8 and X24, signal the one child after stop_ms.
   Count only time from the signal to the last poll that saw it running. */
static long command_end(long stop_ms, Outcome *first, Outcome *second)
{
    struct timespec stop, nap = {0, 2000000};
    long ran = 0;
    int sent = 0;
    for (;;) {
        long now = sent ? elapsed_ms(&stop) : 0;
        int a = command_running(&started[0], first);
        int b = second && command_running(&started[1], second);
        if (!a && !b)
            break;
        if (a)
            ran = now;
        if (a && !sent && stop_ms >= 0 && elapsed_ms(&started[0].from) >= stop_ms) {
            sent = !kill(started[0].pid, SIGINT);
            clock_gettime(CLOCK_MONOTONIC, &stop);
        }
        nanosleep(&nap, NULL);
    }
    return ran;
}

/* The test starts both before it waits. It does not know if both were past step 6
   at the same time. */
static void two_processes(void)
{
    Outcome a, b;
    int ok;
    record_new();
    command_start(&started[0], record_argv, NULL, "run.out", "run.err");
    command_start(&started[1], record_argv, NULL, "two.out", "two.err");
    command_end(-1, &a, &b);
    ok = (outcome_good(&a, 0, &first_use) && outcome_good(&b, 1, &replay))
      || (outcome_good(&b, 0, &first_use) && outcome_good(&a, 1, &replay));
    if (!judge("C5 two processes give one FirstUse and one SESSION_REPLAY", ok)) {
        outcome_show(&a, 0, &first_use);
        outcome_show(&b, 1, &replay);
    }
    dir_holds("C5 DIR has only the record", &record);
    outcome_free(&a);
    outcome_free(&b);
}

/* C6 and C7. The changed bit is in the decision of slot 0, so only H shows it. */
static void record_faults(void)
{
    char path[S12_PATH];
    Blob bad = {NULL, 0}, line = {NULL, 0};
    copy_of(&record, &bad);
    bad.p[AT_DECISION] ^= 1;
    record_new();
    /* record_path starts at the current directory, not at home. */
    need(path_join(path, sizeof(path), record_path, run_name)
         && file_make(AT_FDCWD, path, &bad, 0600), "record");
    need(refusal_line(&line, "SESSION_RECORD", NULL), "line");
    reply("C6 one changed bit in the record", record_argv, 1, &line);
    dir_holds("C6 the damaged record is not changed", &bad);
    need(record_remove() || setup_fault("cannot remove", "record"), "record");
    reply("C7 DIR is absent", record_argv, 1, &line);
    judge("C7 DIR is still absent", path_absent(record_path));
    blob_free(&bad);
    blob_free(&line);
}

/* C1 took ms. The first signal comes after half of that time. A try with a complete
   reply does not count if the command ended before the signal or soon after it, because
   the interrupt was late. The next try has half of the delay. A command that loses the
   signal runs for half of ms or more after it. So a complete reply more than a quarter
   of ms after the signal is a failure. An interrupt after the link can leave a
   complete record and no reply. Check the replay, then try earlier. C8 needs
   at least one interrupt before the link. */
static void interrupted(long ms)
{
    Outcome r;
    char why[TEXT];
    unsigned i;
    long delay = ms/2, ran;
    int full, stopped, linked, late = 1, ok = 0;
    for (i = 0; late && i < STOP_TRIES; ++i) {
        record_new();
        command_start(&started[0], record_argv, NULL, "run.out", "run.err");
        ran = command_end(delay, &r, NULL);
        full = outcome_good(&r, 0, &first_use);
        stopped = outcome_good(&r, 130, &nothing);
        linked = stopped && record_matches(&record, why, sizeof(why));
        late = linked || (full && ran <= ms/4);
        ok = stopped && !linked;
        printf("  NOTE C8: SIGINT after %ld ms%s\n", delay,
               linked ? ", the link came first" : late ? ", the reply came first" : "");
        if (linked)
            reply("C8 replay after the link", record_argv, 1, &replay);
        if (late)
            dir_holds("C8 a late interrupt leaves the record", &record);
        if (full && !late)
            printf("  the command lost the signal and ran for %ld ms after it, limit %ld ms\n",
                   ran, ms/4);
        if (!late && !ok)
            outcome_show(&r, 130, &nothing);
        outcome_free(&r);
        delay /= 2;
    }
    if (!judge("C8 an interrupt before the link gives exit 130 and no output", ok))
        return;
    dir_holds("C8 an interrupt leaves DIR empty", NULL);
    reply("C8 the same files after the interrupt", record_argv, 0, &first_use);
    dir_holds("C8 DIR has only the record", &record);
}

/* M01 and M02. Two calls with the real proof do not fit in a Blob. So the second call of the
   first process has a false proof of one byte: step 6 refuses it before the check of step 7. */
static void used_by_mcp(const Blob *file)
{
    Blob stub = {NULL, 0}, in = {NULL, 0}, want = {NULL, 0};
    record_new();
    need(wrap_proof(&good, &stub), "proof file");
    call_add(&in, "1", file);
    call_add(&in, "2", &stub);
    result_add(&want, "1", &first_use, 0);
    result_add(&want, "2", &replay, 1);
    reply_by_mcp("M01 and M02 the first use and a replay in one MCP process", &in, &want);
    dir_holds("M01 DIR has only the record", &record);
    blob_free(&in);
    blob_free(&want);
    call_add(&in, "2", file);
    result_add(&want, "2", &replay, 1);
    reply_by_mcp("M02 a replay in a new MCP process", &in, &want);
    dir_holds("M02 the record is not changed", &record);
    blob_free(&stub);
    blob_free(&in);
    blob_free(&want);
}

/* The nonblocking writes and the wait for the reply share the command's time limit. */
static int pipe_give(int fd, const Blob *b, const struct timespec *from)
{
    struct pollfd one = {fd, POLLOUT, 0};
    size_t done = 0;
    void (*previous)(int) = signal(SIGPIPE, SIG_IGN);
    if (previous == SIG_ERR)
        return 0;
    while (done < b->n) {
        long left = LIMIT_MS - elapsed_ms(from);
        int ready;
        ssize_t k;
        if (left <= 0)
            break;
        ready = poll(&one, 1, (int)left);
        if (ready < 0 && errno == EINTR)
            continue;
        if (ready <= 0 || !(one.revents & POLLOUT))
            break;
        k = write(fd, b->p + done, b->n - done);
        if (k < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
            continue;
        if (k <= 0)
            break;
        done += (size_t)k;
    }
    return signal(SIGPIPE, previous) != SIG_ERR && done == b->n;
}

/* The output file has a complete line. The command makes this file after its start. */
static int line_there(const char *name)
{
    char last = 0;
    int fd = openat(home, name, O_RDONLY | O_CLOEXEC);
    int ok = fd >= 0 && lseek(fd, -1, SEEK_END) >= 0 && read(fd, &last, 1) == 1 && last == '\n';
    if (fd >= 0)
        close(fd);
    return ok;
}

/* X24. The input stays open after the call, so the server waits for the next line. */
static void interrupted_by_mcp(const Blob *file)
{
    struct timespec nap = {0, 2000000};
    Blob in = {NULL, 0}, want = {NULL, 0};
    Outcome r;
    char name[32];
    int end[2], sent;
    record_new();
    call_add(&in, "1", file);
    result_add(&want, "1", &first_use, 0);
    need((!pipe(end) && fcntl(end[0], F_SETFD, FD_CLOEXEC) != -1
          && fcntl(end[1], F_SETFD, FD_CLOEXEC) != -1 && fcntl(end[1], F_SETFL, O_NONBLOCK) != -1)
         || setup_fault("cannot make", "a pipe"), "pipe");
    snprintf(name, sizeof(name), "/dev/fd/%d", end[0]); /* command_child opens its input by name */
    command_start(&started[0], mcp_argv, name, "run.out", "run.err");
    close(end[0]);
    sent = pipe_give(end[1], &in, &started[0].from);
    while (sent && command_running(&started[0], &r) && !line_there("run.out"))
        nanosleep(&nap, NULL);
    command_end(0, &r, NULL);
    close(end[1]);
    if (!sent)
        printf("  X24 could not send the full request\n");
    if (!judge("X24 SIGINT after the MCP reply gives exit 130 and no more output",
               sent && outcome_good(&r, 130, &want)))
        outcome_show(&r, 130, &want);
    dir_holds("X24 DIR has only the record", &record);
    outcome_free(&r);
    blob_free(&in);
    blob_free(&want);
}

static void by_mcp(void)
{
    Blob file = {NULL, 0};
    proof_file(&file, &good, proof.p, proof.n);
    used_by_mcp(&file);
    interrupted_by_mcp(&file);
    blob_free(&file);
}

static void serve(unsigned seconds)
{
    need(server_start(&server, langc, record_path, seconds), "serve");
}

/* Send the good statement and a proof FILE. */
static void reply_by_http(const char *name, const Blob *file, int limit_ms, int status, const Blob *line)
{
    Blob got = {NULL, 0}, want = {NULL, 0};
    int ended = server_ask(&server, &good, file, limit_ms, &got);
    need((ended || !fault[0]) && reply_add(&want, &got, status, line), name);
    if (!judge(name, ended && blob_same(&got, &want))) {
        printf("  the reply has %s\n", ended ? "an end" : "no end");
        show("expected reply", &want);
        show("actual reply", &got);
    }
    blob_free(&got);
    blob_free(&want);
}

static void serve_end(const char *name)
{
    need(server_stop(&server, HTTP_LIMIT_MS), name);
    if (!judge(name, outcome_good(&server.end, 130, &server.url)))
        outcome_show(&server.end, 130, &server.url);
    outcome_free(&server.end);
}

/* Z2, after C1 to C3: the record in DIR is that of the command line. Step 6 finds it, so there is
   no check of step 7. */
static void replay_by_http(void)
{
    Blob file = {NULL, 0};
    proof_file(&file, &good, proof.p, proof.n);
    serve(HTTP_ALARM_S);
    reply_by_http("Z2 the good proof by HTTP after the command line", &file, HTTP_LIMIT_MS, 409, &replay);
    serve_end("Z2 SIGINT ends the server with exit 130");
    dir_holds("Z2 the record is not changed", &record);
    blob_free(&file);
}

/* Z1 and Z3. The stub has a false proof of one byte. As the first request it comes to the check of
   step 7. After the record is made, step 6 refuses it. The request between has the full check of the
   real proof, so its read has the limit of a command. */
static void used_by_http(void)
{
    Blob file = {NULL, 0}, stub = {NULL, 0}, line = {NULL, 0}, in = {NULL, 0}, want = {NULL, 0};
    proof_file(&file, &good, proof.p, proof.n);
    need(wrap_proof(&good, &stub), "proof file");
    need(refusal_line(&line, "SESSION_PROOF", air_error(direct(&good, stub.p + stub.n - 1, 1))), "line");
    record_new();
    serve(LIMIT_MS/1000 + HTTP_ALARM_S);
    reply_by_http("Z1 a false proof as the first request", &stub, HTTP_LIMIT_MS, 422, &line);
    dir_holds("Z1 a false proof by HTTP makes no record", NULL);
    reply_by_http("Z1 the first use by HTTP", &file, LIMIT_MS, 200, &first_use);
    reply_by_http("Z1 a replay in the same HTTP process", &stub, HTTP_LIMIT_MS, 409, &replay);
    serve_end("Z1 SIGINT ends the server with exit 130");
    dir_holds("Z1 DIR has only the record", &record);
    reply("Z3 the good files by the command after HTTP", record_argv, 1, &replay);
    dir_holds("Z3 the record is not changed by the command", &record);
    call_add(&in, "1", &file);
    result_add(&want, "1", &replay, 1);
    reply_by_mcp("Z3 the good files by MCP after HTTP", &in, &want);
    dir_holds("Z3 the record is not changed by MCP", &record);
    blob_free(&file);
    blob_free(&stub);
    blob_free(&line);
    blob_free(&in);
    blob_free(&want);
}

static void with_record(void)
{
    long ms;
    record_make();
    accepted_line(&first_use, "FirstUse");
    need(refusal_line(&replay, "SESSION_REPLAY", NULL), "line");
    ms = record_used();
    replay_by_http();
    false_proof();
    two_processes();
    record_faults();
    interrupted(ms);
    by_mcp();
    used_by_http();
    blob_free(&first_use);
    blob_free(&replay);
    blob_free(&record);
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
