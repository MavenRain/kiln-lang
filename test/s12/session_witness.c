/* The witness and the statement of a finished run, in memory. The rows of the
   relation get the same audit as in test/air_rows.c. A proof is made only with
   the second argument "proof". Then no other check runs. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include <errno.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "../../src/air_internal.h"
#include "../../src/fs.h"
#include "../../src/runtime.h"
#include "directory.h"

/* The test stands between runproof.c and some functions that it calls. The
   headers come first, so the macros do not change a declaration. */
static AirError watched_prove(const AirStatement *s, const AirWitness *w,
                              const AirTags *tags, const AirBlinders *links,
                              AirDigestOf digest, void *context,
                              AirInitial *first, AirProof *out, AirWork *work);
static AirError watched_verify(const AirStatement *s, const AirTags *tags,
                               const AirSessionDigest *session, const AirInitial *first,
                               const unsigned char *data, size_t n);
static FsCode watched_atomic(int root, const char *path, unsigned mode, FileWriter write_file,
                             void *arg);
static FsCode watched_remove(int root, const char *path);
static FsCode watched_recover(BuildTree *tree);
static void watched_free(void *p);
static int watched_flush(FILE *out);
static int watched_sync(int fd);
static void note_print(void);
#define air_prove_session watched_prove
#define air_verify_session watched_verify
#define fs_atomic watched_atomic
#define fs_remove watched_remove
#define cache_recover watched_recover
#define free watched_free
#define fflush watched_flush
#define fsync watched_sync
#define printf(...) (note_print(), printf(__VA_ARGS__))
#include "../../src/runproof.c"
#undef printf
#undef fsync
#undef fflush
#undef free
#undef fs_remove
#undef cache_recover
#undef fs_atomic
#undef air_verify_session
#undef air_prove_session
#include "../air_case.h"
#include "../domain.h"

enum { ACTIONS = 4, FILES = 6, ALL = 15 };

/* One run with the entries that were there before it. */
typedef struct {
    BuildGraph graph;
    RunOptions options;
    CacheList cache;
    LiveRun run;
    AirOptions choices;
    AirWitness witness;
    AirStatement statement;
    AirReceipt receipt;
    AirError fault;
} Trip;

static const char *const texts[FILES] = {"A", "B#old", "A", "AB", "A", "ABA"};
static const ZkE test_pole = {{3}, {1}};
static volatile sig_atomic_t halt_flag;
static Trip cold, warm, again, mixed, partial, restored, twin, doubled, picked, spoiled;
static AirWitness model;
static AirOptions model_options;
static AirCircuit *circuit;
static AirMain *main_rows;
static AirLookup *lookups;
static unsigned noted, missed;

static void note(const char *name, int ok)
{
    ++noted;
    missed += !ok;
    printf("%s %s\n", ok ? "ok" : "FAIL", name);
}

static void note_fault(const char *name, AirError got, AirError want)
{
    note(name, got == want);
    if (got != want)
        printf("  got %s, not %s\n", air_error(got), air_error(want));
}

static void new_home(const char *base, char *path, Digest *tool)
{
    int root = test_tree(base);
    strcpy(path, workspace);
    *tool = copy_tool(root, "build/test-tool", "/tools/cc");
    put_bytes(root, "source/src/seed.c", texts[0], strlen(texts[0]));
    put_bytes(root, "source/src/comment.c", texts[1], strlen(texts[1]));
    NEED(!close(root));
}

static void put_home(const char *home, const char *path, const void *p, size_t n)
{
    int root = open(home, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    NEED(root >= 0);
    put_bytes(root, path, p, n);
    NEED(!close(root));
}

/* The diamond of test/s9/Diamond.kiln. With twins, slot 4 is the action of
   slot 0 again, so it is no representative. */
static void new_graph(BuildGraph *g, const Digest *tool, int twins)
{
    BuildIssue issue = {0};
    unsigned i;
    example(&model, &model_options, 1);
    *g = model.graph;
    for (i = 0; i < ACTIONS; ++i)
        g->rule[i].cmd.tool.digest = *tool;
    if (twins) {
        g->rule[ACTIONS] = g->rule[0];
        g->count = g->capacity = ACTIONS+1;
    }
    NEED(build_graph(g, &issue) == BUILD_OK && g->keys == ALL);
    NEED(!twins || g->key[ACTIONS] == 0);
}

static void commit_trip(Trip *t)
{
    t->fault = session_witness(&t->graph, &t->run, &t->cache, &t->options,
                               &t->choices, &t->witness);
    if (!t->fault)
        t->fault = session_commit(&t->graph, &t->run, &t->choices, &t->witness,
                                  &t->statement, &t->receipt);
}

static void run_trip(const char *home, const BuildGraph *g, int force, int repeat, Trip *t)
{
    BuildTree tree;
    memset(t, 0, sizeof(*t));
    t->graph = *g;
    t->options.force = force;
    t->options.repeat = repeat;
    t->options.stop = &halt_flag;
    NEED(tree_open(&tree, home, TREE_BUILD) == FS_OK);
    NEED(cache_recover(&tree) == FS_OK);
    NEED(cache_list(&tree, &halt_flag, &t->cache) == FS_OK);
    execute_files(&tree, &t->graph, &t->options, &t->run);
    tree_close(&tree);
    NEED(t->run.status == RUN_OK && t->run.done == g->keys);
    commit_trip(t);
}

/* Each representative has the decision, and each other slot has none. */
static int decided(const AirOptions *o, AirDecision want)
{
    unsigned i;
    for (i = 0; i < BUILD_SLOTS; ++i)
        if (o->step[i].decision != (i < ACTIONS ? want : AIR_SKIP) || o->step[i].found)
            return 0;
    return 1;
}

/* Slot i has decision i of the table, and each slot after them has none. */
static int chosen(const AirOptions *o, const AirDecision *want, unsigned count)
{
    unsigned i;
    for (i = 0; i < BUILD_SLOTS; ++i)
        if (o->step[i].decision != (i < count ? want[i] : AIR_SKIP) || o->step[i].found)
            return 0;
    return 1;
}

static int rows_hold(const Trip *t)
{
    AirFault where = {0};
    AirError e = t->fault;
    if (!e)
        e = air_compile(&t->statement, circuit);
    if (!e)
        e = air_trace(circuit, &t->witness, main_rows);
    if (!e)
        e = air_lookup(circuit, main_rows, test_pole, lookups, &where);
    if (!e)
        e = air_audit(circuit, main_rows, lookups, test_pole, &where);
    if (e)
        printf("  rows: %s at row %u, identity %u\n", air_error(e), where.row, where.identity);
    return !e;
}

/* The digests come from the known bytes, not from the run. */
static int files_hold(const AirWitness *w, const char *const *text, unsigned count)
{
    unsigned i;
    for (i = 0; i < count; ++i) {
        Digest want, got;
        ZkDigest raw;
        sha3_256(want.hex, text[i], strlen(text[i]));
        memcpy(raw.bytes, w->file[i].bytes, sizeof(raw.bytes));
        air_hex(raw, &got);
        if (w->file[i].n != 32 || strcmp(want.hex, got.hex))
            return 0;
    }
    return 1;
}

static unsigned valid_entries(const AirWitness *w)
{
    unsigned i, n = 0;
    for (i = 0; i < AIR_CACHE_SLOTS; ++i)
        n += w->cache[i].valid;
    return n;
}

/* Entry i of the witness is entry i of the list. */
static int list_kept(const Trip *t)
{
    unsigned i;
    for (i = 0; i < t->cache.count; ++i) {
        Digest got;
        air_hex(t->witness.cache[i].snapshot, &got);
        if (!t->witness.cache[i].valid || strcmp(got.hex, t->cache.entry[i].snapshot.hex))
            return 0;
    }
    return valid_entries(&t->witness) == t->cache.count;
}

/* The receipt of the run that made the entries has their bindings. */
static int bindings_kept(const AirWitness *w, const AirReceipt *r)
{
    unsigned i, j, n = 0;
    for (i = 0; i < ACTIONS; ++i)
        for (j = 0; j < AIR_CACHE_SLOTS; ++j)
            n += w->cache[j].valid &&
                 !memcmp(&w->cache[j].snapshot, &r->snapshot[i], sizeof(ZkDigest)) &&
                 !memcmp(&w->cache[j].binding, &r->binding[i], sizeof(ZkDigest));
    return n == ACTIONS;
}

/* The number of entries that belong to no action of the run. */
static unsigned strangers(const AirWitness *w, const AirReceipt *r)
{
    unsigned i, j, n = 0;
    for (j = 0; j < AIR_CACHE_SLOTS; ++j) {
        for (i = 0; i < ACTIONS; ++i)
            if (!memcmp(&w->cache[j].snapshot, &r->snapshot[i], sizeof(ZkDigest)))
                break;
        n += w->cache[j].valid && i == ACTIONS;
    }
    return n;
}

/* Slot 1 reads the changed source, and slot 3 reads the output of slot 1. */
static void edit_checks(const char *home, const BuildGraph *g)
{
    static const AirDecision want[ACTIONS] = {AIR_HIT, AIR_RUN, AIR_HIT, AIR_RUN};
    static const char *const bytes[FILES] = {"A", "C#old", "A", "AC", "A", "ACA"};
    put_home(home, "source/src/comment.c", bytes[1], strlen(bytes[1]));
    run_trip(home, g, 0, 0, &partial);
    note("W9 slots 1 and 3 run, slots 0 and 2 are hits",
         partial.run.executed == (1u << 1 | 1u << 3) && partial.run.hits == (1u << 0 | 1u << 2));
    note("W9 decisions", chosen(&partial.choices, want, ACTIONS));
    note("W9 all entries", partial.cache.count == ACTIONS && list_kept(&partial));
    note("W9 digests of the files", files_hold(&partial.witness, bytes, FILES));
    note_fault("W9 commit", partial.fault, AIR_OK);
    note("W9 decisions in the statement", !partial.fault &&
         chosen(&partial.statement.options, want, ACTIONS));
    note("W9 rows", rows_hold(&partial));

    put_home(home, "source/src/comment.c", texts[1], strlen(texts[1]));
    run_trip(home, g, 0, 0, &restored);
    note("W10 each action is a hit", restored.run.hits == ALL && !restored.run.executed);
    note("W10 decisions", decided(&restored.choices, AIR_HIT));
    note("W10 all entries", restored.cache.count == ACTIONS+2 && list_kept(&restored));
    note("W10 bindings", bindings_kept(&restored.witness, &cold.receipt));
    note_fault("W10 commit", restored.fault, AIR_OK);
    note("W10 two entries belong to no action", !restored.fault &&
         strangers(&restored.witness, &restored.receipt) == 2);
    note("W10 digests of the files", files_hold(&restored.witness, texts, FILES));
    note("W10 rows", rows_hold(&restored));
}

static void turn(Digest *d)
{
    d->hex[0] = d->hex[0] == '0' ? '1' : '0';
}

static void spoil(const Trip *from, const char *name, Digest *d)
{
    turn(d);
    commit_trip(&spoiled);
    note_fault(name, spoiled.fault, AIR_WITNESS);
    spoiled = *from;
}

/* Action 0 of the diamond alone. The other slots are empty. */
static BuildRule *lone_rule(BuildGraph *g, const Digest *tool)
{
    example(&model, &model_options, 1);
    *g = model.graph;
    memset(&g->rule[1], 0, (BUILD_SLOTS-1)*sizeof(g->rule[1]));
    g->count = g->capacity = 1;
    g->rule[0].cmd.tool.digest = *tool;
    return &g->rule[0];
}

/* One action with the outputs obj/a.o and obj/b.o. */
static void pair_graph(BuildGraph *g, const Digest *tool)
{
    BuildIssue issue = {0};
    BuildRule *r = lone_rule(g, tool);
    BuildArg *a;
    strcpy(r->cmd.tool.path, "/tools/pair");
    strcpy(r->outputs[r->count].path, "obj/b.o");
    a = &r->cmd.args[r->cmd.argc++];
    a->kind = ARG_WRITE;
    a->loc = r->outputs[r->count++];
    NEED(build_graph(g, &issue) == BUILD_OK && g->keys == 1);
}

/* build/test-tool writes the same bytes to each output of an action. So this
   program is also a tool: output k gets the input and then the digit k. */
static int pair_tool(int argc, char **argv)
{
    char text[64];
    FILE *in = argc == 4 ? fopen(argv[1], "rb") : NULL;
    size_t n = in ? fread(text, 1, sizeof(text), in) : 0;
    int i, bad = !in || ferror(in) || fclose(in);
    for (i = 2; !bad && i < 4; ++i) {
        FILE *out = fopen(argv[i], "wb");
        bad = !out || fwrite(text, 1, n, out) != n || fputc('0' + i-2, out) == EOF ||
              fclose(out);
    }
    return bad;
}

static void pair_checks(const char *base)
{
    static const AirDecision want[] = {AIR_RUN};
    static const char *const bytes[] = {"A", "A0", "A1"};
    char home[sizeof(workspace)];
    BuildGraph graph;
    int root = test_tree(base);
    Digest tool = copy_tool(root, "build/s12-session-witness-test", "/tools/pair");
    strcpy(home, workspace);
    NEED(!close(root));
    put_home(home, "source/src/seed.c", bytes[0], strlen(bytes[0]));
    pair_graph(&graph, &tool);
    run_trip(home, &graph, 0, 0, &doubled);
    note("W12 the run starts the action", doubled.run.executed == 1 && !doubled.run.hits);
    note("W12 decisions", chosen(&doubled.choices, want, 1));
    note("W12 digests of the two outputs", files_hold(&doubled.witness, bytes, 3));
    note_fault("W12 commit", doubled.fault, AIR_OK);
    note("W12 rows", rows_hold(&doubled));
}

/* One action that can read src/x.h and src/y.h. Its first input names the file
   that the tool copies. */
static void choice_graph(BuildGraph *g, const Digest *tool)
{
    static const char *const optional[] = {"src/x.h", "src/y.h"};
    BuildIssue issue = {0};
    BuildCmd *c = &lone_rule(g, tool)->cmd;
    unsigned i;
    c->args[4] = c->args[1];
    c->args[1] = c->args[0];
    memset(&c->args[0], 0, sizeof(c->args[0]));
    c->args[0].kind = ARG_LITERAL;
    strcpy(c->args[0].loc.path, "headers");
    for (i = 0; i < 2; ++i) {
        c->args[2+i].kind = ARG_DISCOVER;
        c->args[2+i].loc.source = 1;
        strcpy(c->args[2+i].loc.path, optional[i]);
    }
    c->argc = 5;
    NEED(build_graph(g, &issue) == BUILD_OK && g->keys == 1);
}

/* Only slot 0 has an outcome. */
static int lone_outcome(const AirOptions *o, AirDecision decision, unsigned found)
{
    unsigned i;
    for (i = 1; i < BUILD_SLOTS; ++i)
        if (o->step[i].decision != AIR_SKIP || o->step[i].found)
            return 0;
    return o->step[0].decision == decision && o->step[0].found == found;
}

/* Bit k of the outcome is input k of the action, so src/y.h has bit 2. */
static void choice_checks(const char *base)
{
    static const char *const bytes[] = {"src/y.h\n", "X", "Y", "Y"};
    char home[sizeof(workspace)];
    BuildGraph graph;
    Digest tool;
    int root;
    new_home(base, home, &tool);
    put_home(home, "source/src/seed.c", bytes[0], strlen(bytes[0]));
    put_home(home, "source/src/x.h", bytes[1], strlen(bytes[1]));
    put_home(home, "source/src/y.h", bytes[2], strlen(bytes[2]));
    choice_graph(&graph, &tool);
    run_trip(home, &graph, 0, 0, &picked);
    note("W11 the run starts the action", picked.run.executed == 1 && !picked.run.hits);
    note("W11 the tool takes the second file", lone_outcome(&picked.choices, AIR_RUN, 4));
    note("W11 digests of the files", files_hold(&picked.witness, bytes, 4));
    note_fault("W11 commit", picked.fault, AIR_OK);
    note("W11 the choice is in the statement", !picked.fault &&
         lone_outcome(&picked.statement.options, AIR_RUN, 4));
    note("W11 rows", rows_hold(&picked));

    run_trip(home, &graph, 0, 0, &picked);
    note("W11 the next run is a hit", picked.run.hits == 1 && !picked.run.executed);
    note("W11 a hit keeps the choice", lone_outcome(&picked.choices, AIR_HIT, 4));
    note_fault("W11 commit of the hit", picked.fault, AIR_OK);
    note("W11 rows of the hit", rows_hold(&picked));

    root = open(home, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    NEED(root >= 0 && !unlinkat(root, "source/src/x.h", 0) && !close(root));
    run_trip(home, &graph, 0, 0, &picked);
    note_fault("W11 an absent file has no witness", picked.fault, AIR_FILE);
}

static void wrong_digests(void)
{
    spoiled = cold;
    commit_trip(&spoiled);
    note_fault("W5 a copy with no change", spoiled.fault, AIR_OK);
    spoiled = cold;
    spoil(&cold, "W5 output of slot 0", &spoiled.run.step[0].row.outputs[0].digest);
    spoil(&cold, "W5 output of slot 1", &spoiled.run.step[1].row.outputs[0].digest);
    spoil(&cold, "W5 source of slot 0", &spoiled.run.step[0].row.reads[0].digest);
    spoil(&cold, "W5 source of slot 1", &spoiled.run.step[1].row.reads[1].digest);
    /* No action reads this output, so only the entry of the hit has it. */
    spoiled = warm;
    spoil(&warm, "W5 last output of a hit", &spoiled.run.step[3].row.outputs[0].digest);
}

static void wrong_lists(void)
{
    unsigned char *bytes = (unsigned char *)&spoiled.witness;
    unsigned i, j;
    size_t k, changed = 0;
    note("W6 the list has the four entries", warm.cache.count == ACTIONS);
    for (i = 0; i < ACTIONS; ++i) {
        spoiled = warm;
        for (j = i+1; j < ACTIONS; ++j)
            spoiled.cache.entry[j-1] = spoiled.cache.entry[j];
        --spoiled.cache.count;
        commit_trip(&spoiled);
        note_fault("W6 one entry removed", spoiled.fault, AIR_WITNESS);
    }
    spoiled = warm;
    spoiled.cache.count = CACHE_LIST+1;
    memset(bytes, 0xa5, sizeof(spoiled.witness));
    commit_trip(&spoiled);
    note_fault("W7 count 9", spoiled.fault, AIR_LIMIT);
    for (k = 0; k < sizeof(spoiled.witness); ++k)
        changed += bytes[k] != 0xa5;
    note("W7 the witness is not written", !changed);
}

/* The parts of a session proof. SECRETS counts the blinders of S9 and those of
   the tags. The offsets are those of the statement file. */
enum { SECRETS = 4 + ACTIONS, RUN_AT = 12, PLAN_AT = 44, ROOT_FIELD = 32 };

static SessionWork session;
static SessionDraft draft;
static SessionProof proven;
static SvStatement reread;

static int all_same(const void *data, size_t n, unsigned char value)
{
    const unsigned char *p = data;
    size_t i;
    for (i = 0; i < n; ++i)
        if (p[i] != value)
            return 0;
    return 1;
}

static int same_digest(const ZkDigest *a, const ZkDigest *b)
{
    return !memcmp(a->bytes, b->bytes, sizeof(a->bytes));
}

/* What the watched functions do. PROVE_FAULT gets a digest and then fails.
   PROVE_STOP sets the stop flag after the digest. With PROVE_REFUSED the prover
   gives a proof and the verifier refuses it. */
typedef enum { PROVE_FAKE, PROVE_FAULT, PROVE_STOP, PROVE_REFUSED, PROVE_REAL } ProveMode;

static const unsigned char fake_proof[] = "known proof bytes";
static ProveMode prover;
static unsigned char sealed_file[SV_STATEMENT_CAP]; /* the statement after its digest */
static size_t sealed_size;
static ZkDigest sealed_digest;
static long reply_size; /* the size of the output file at the call of the prover */
static ZkDigest given[4 + BUILD_SLOTS]; /* the secrets that the prover got */
static unsigned given_count;
static const unsigned char *given_draft;
static int draft_clear; /* 1 only if all bytes were zero at the call of free */

/* What happens in one watched call. FLUSH is the flush of the build reply, LINE
   the flush after the session line, PROOF the call that writes the proof file
   and SYNC the fsync of that file. OLD_FAULT is a fault of an earlier write:
   only the mark of stdout shows it. SYNC_TERM is SIGTERM and then a fault. LIMIT
   is a file size limit in the call that writes the file of that name. */
typedef enum {
    CALL_PLAIN, CALL_FLUSH_FAULT, CALL_FLUSH_OLD_FAULT, CALL_FLUSH_INT, CALL_LINE_INT,
    CALL_LINE_FAULT, CALL_PROOF_TERM, CALL_SYNC_INT, CALL_SYNC_FAULT, CALL_SYNC_TERM,
    CALL_STATEMENT_LIMIT, CALL_PROOF_LIMIT
} CallMode;

/* The points in the store where the test reads the mask. */
enum { AT_SYNC = 1, AT_PROOF_SYNC = 2, AT_WRITE = 4, AT_PROOF_WRITE = 8, AT_REMOVE = 16 };

static CallMode call_mode;
static int call_event; /* 1 only if the event of call_mode did happen */
static unsigned prover_calls, prints, syncs, flushes;
static unsigned points_seen, points_open; /* OPEN: the mask was not the one of the store */
static unsigned stores_open;
static int end_marked; /* 1 only if stdout had the mark of a fault after session_end */
static int print_held; /* 1 only if SIGINT was blocked at the first print call */
static long synced_size; /* the size of the proof file at its fsync */
static volatile sig_atomic_t inside, removals;
static volatile sig_atomic_t caught, caught_signal, caught_inside, caught_removals;
static volatile long caught_size; /* the size of the output file at the signal */
static sigset_t case_mask;
static int int_blocked; /* 1 only if the process blocks SIGINT before session_end */
static int in_case; /* 1 only while the signals of a case are set */
static int mask_kept;
static unsigned masks_lost;
static unsigned prover_masks; /* calls of the prover with another mask */
static struct sigaction case_size; /* the action of SIGXFSZ, as the system gives it back */
static int size_kept; /* 1 only if SIGXFSZ had its old action after session_end */
static unsigned sizes_lost;
static const unsigned char *proof_buffer; /* the one that the fake prover gave */
static unsigned releases, buffers, misreleased;
static const unsigned char *statement_buffer; /* the one that the prover got */
static unsigned statement_releases, statements, statements_misreleased;

static long output_size(void)
{
    struct stat st;
    return fstat(STDOUT_FILENO, &st) ? -1 : (long)st.st_size;
}

/* For SIGINT this is `cancel` of runcli.c. */
static void take_signal(int sig)
{
    ++caught;
    caught_signal = sig;
    caught_inside |= inside;
    caught_removals = removals;
    caught_size = output_size();
    halt_flag |= sig == SIGINT;
}

/* The action of SIGXFSZ before session_end. */
static void (*size_handler)(int) = take_signal;

static void raise_inside(int sig)
{
    call_event = 1;
    inside = 1;
    NEED(!raise(sig));
}

static int mask_is(const sigset_t *want)
{
    sigset_t now;
    int i;
    NEED(!sigprocmask(SIG_BLOCK, NULL, &now));
    for (i = 1; i < NSIG; ++i)
        if (sigismember(&now, i) != sigismember(want, i))
            return 0;
    return 1;
}

/* The first two cannot wait. The next four come from a fault of the program.
   SIGXFSZ is ignored in the store. Each other signal must wait. */
static void note_store(unsigned point)
{
    static const int loose[] = {SIGKILL, SIGSTOP, SIGFPE, SIGILL, SIGSEGV, SIGBUS, SIGXFSZ};
    sigset_t want;
    size_t i;
    sigfillset(&want);
    for (i = 0; i < sizeof(loose)/sizeof(loose[0]); ++i)
        sigdelset(&want, loose[i]);
    points_seen |= point;
    points_open |= mask_is(&want) ? 0 : point;
}

static void note_print(void)
{
    sigset_t now;
    if (prints++)
        return;
    NEED(!sigprocmask(SIG_BLOCK, NULL, &now));
    print_held = sigismember(&now, SIGINT) == 1;
}

/* A read of a stream that is only for output sets the mark of a fault. */
static void mark_fault(FILE *out)
{
    call_event = 1;
    NEED(fgetc(out) == EOF && ferror(out));
}

/* The first flush is that of the build reply. A flush after a print call is that
   of the session line. A fault sets the mark of stdout, as in the library. */
static int watched_flush(FILE *out)
{
    int end, first = !flushes++, line = prints > 0;
    if ((first && call_mode == CALL_FLUSH_FAULT) || (line && call_mode == CALL_LINE_FAULT)) {
        mark_fault(out);
        errno = EIO;
        return EOF;
    }
    if (first && call_mode == CALL_FLUSH_OLD_FAULT)
        mark_fault(out);
    if ((first && call_mode == CALL_FLUSH_INT) || (line && call_mode == CALL_LINE_INT))
        raise_inside(SIGINT);
    end = fflush(out);
    inside = 0;
    return end;
}

/* The second call is that of the proof file. */
static int watched_sync(int fd)
{
    struct stat st;
    int end;
    note_store(++syncs == 2 ? AT_PROOF_SYNC : AT_SYNC);
    if (syncs != 2)
        return fsync(fd);
    synced_size = fstat(fd, &st) ? -1 : (long)st.st_size;
    end = fsync(fd);
    if (call_mode == CALL_SYNC_INT || call_mode == CALL_SYNC_TERM)
        raise_inside(call_mode == CALL_SYNC_INT ? SIGINT : SIGTERM);
    inside = 0;
    if (call_mode != CALL_SYNC_FAULT && call_mode != CALL_SYNC_TERM)
        return end;
    call_event = 1;
    errno = EIO;
    return -1;
}

static FsCode watched_remove(int root, const char *path)
{
    FsCode code;
    note_store(AT_REMOVE);
    code = fs_remove(root, path);
    ++removals;
    return code;
}

static AirError watched_prove(const AirStatement *s, const AirWitness *w,
                              const AirTags *tags, const AirBlinders *links,
                              AirDigestOf digest, void *context,
                              AirInitial *first, AirProof *out, AirWork *work)
{
    const SessionProof *made = context;
    AirInitial root;
    AirSessionDigest seal;
    AirError e;
    ++prover_calls;
    prover_masks += in_case && !mask_is(&case_mask);
    NEED(links->count <= BUILD_SLOTS);
    memcpy(given, w->blind, sizeof(w->blind));
    memcpy(given+4, links->blind, links->count*sizeof(given[0]));
    given_count = 4 + links->count;
    given_draft = (const unsigned char *)w - offsetof(SessionDraft, witness);
    if (prover == PROVE_REAL)
        return air_prove_session(s, w, tags, links, digest, context, first, out, work);
    reply_size = output_size();
    statement_buffer = made->statement.p;
    statement_releases = 0;
    memset(&root, 0x5a, sizeof(root));
    e = digest(context, &root, &seal);
    if (e || prover == PROVE_FAULT)
        return e ? e : AIR_QUOTIENT;
    NEED(made->statement.n <= sizeof(sealed_file));
    memcpy(sealed_file, made->statement.p, made->statement.n);
    sealed_size = made->statement.n;
    sealed_digest = seal.digest;
    halt_flag |= prover == PROVE_STOP;
    out->data = malloc(sizeof(fake_proof));
    NEED(out->data);
    memcpy(out->data, fake_proof, sizeof(fake_proof));
    out->n = sizeof(fake_proof);
    proof_buffer = out->data;
    releases = 0;
    *first = root;
    return AIR_OK;
}

/* The fake one accepts only the proof, the root and the digest of the fake prover. */
static AirError watched_verify(const AirStatement *s, const AirTags *tags,
                               const AirSessionDigest *session, const AirInitial *first,
                               const unsigned char *data, size_t n)
{
    if (prover == PROVE_REAL)
        return air_verify_session(s, tags, session, first, data, n);
    if (prover == PROVE_REFUSED)
        return AIR_FORMAT;
    return n == sizeof(fake_proof) && !memcmp(data, fake_proof, n) &&
           all_same(first, sizeof(*first), 0x5a) &&
           same_digest(&session->digest, &sealed_digest) ? AIR_OK : AIR_FINAL;
}

/* What happens after a good write of a session file. STOP and LOCK come after the
   first write, the LATE ones after the second. LOCK makes `sessions` read-only. */
typedef enum { WRITE_PLAIN, WRITE_STOP, WRITE_LOCK, WRITE_LATE_STOP, WRITE_LATE_FAULT } WriteMode;

static WriteMode after_write;
static unsigned writes;
static int write_event; /* 1 only if the event of after_write did happen */

/* Each session file has more than 10 bytes. Only the soft limit changes, so that
   it can go up again. */
static void limit_files(struct rlimit *old)
{
    struct rlimit now;
    NEED(!getrlimit(RLIMIT_FSIZE, old));
    now.rlim_cur = 10;
    now.rlim_max = old->rlim_max;
    NEED(!setrlimit(RLIMIT_FSIZE, &now));
}

/* stdout is a regular file too, so the limit is there only in the call of
   fs_atomic. */
static FsCode watched_atomic(int root, const char *path, unsigned mode, FileWriter write_file,
                             void *arg)
{
    FsCode code;
    struct rlimit old;
    int limited = call_mode == (writes ? CALL_PROOF_LIMIT : CALL_STATEMENT_LIMIT);
    unsigned at = after_write == WRITE_STOP || after_write == WRITE_LOCK ? 1 : 2;
    if (call_mode == CALL_PROOF_TERM && writes == 1)
        raise_inside(SIGTERM);
    if (limited)
        limit_files(&old);
    code = fs_atomic(root, path, mode, write_file, arg);
    if (limited)
        NEED(!setrlimit(RLIMIT_FSIZE, &old));
    note_store(writes ? AT_PROOF_WRITE : AT_WRITE);
    inside = 0;
    if (code != FS_OK || ++writes != at || after_write == WRITE_PLAIN)
        return code;
    write_event = 1;
    halt_flag |= after_write == WRITE_STOP || after_write == WRITE_LATE_STOP;
    if (after_write == WRITE_LOCK)
        NEED(!fchmodat(root, "sessions", 0500, 0));
    return after_write == WRITE_LATE_FAULT ? FS_IO : FS_OK;
}

static void watched_free(void *p)
{
    if (p && p == (const void *)given_draft) {
        draft_clear = all_same(p, sizeof(SessionDraft), 0);
        given_draft = NULL;
    }
    if (p && p == (const void *)proof_buffer && ++releases > 1)
        return;
    if (p && p == (const void *)statement_buffer && ++statement_releases > 1)
        return;
    free(p);
}

static void new_session(int listed)
{
    unsigned i;
    memset(&session, 0, sizeof(session));
    for (i = 0; i < sizeof(session.run.bytes); ++i)
        session.run.bytes[i] = (unsigned char)(i+1);
    session.listed = listed;
    session.cache = cold.cache;
}

enum { SOURCE_PATH = sizeof(workspace) + 16 };

/* A regular file with n bytes, and no more. */
static void short_source(const char *home, size_t n, char *path)
{
    unsigned char bytes[128];
    NEED(n <= sizeof(bytes));
    memset(bytes, 0x3c, sizeof(bytes));
    put_home(home, "short", bytes, n);
    snprintf(path, SOURCE_PATH, "%s/short", home);
}

static void random_checks(const char *home)
{
    unsigned char kept[32], one[32], two[32];
    char path[SOURCE_PATH];
    memset(kept, 0xa5, sizeof(kept));
    note("S1 an empty source gives nothing", !random_from("/dev/null", kept, sizeof(kept)));
    note("S1 the output does not change", all_same(kept, sizeof(kept), 0xa5));
    short_source(home, 16, path);
    note("S1 16 bytes of 32 give nothing", !random_from(path, kept, sizeof(kept)));
    note("S1 16 bytes do not change the output", all_same(kept, sizeof(kept), 0xa5));
    note("S1 two draws differ", random_from(random_source, one, sizeof(one)) &&
         random_from(random_source, two, sizeof(two)) && memcmp(one, two, sizeof(one)));
}

static void copy_secrets(const SessionDraft *d, ZkDigest *out)
{
    memcpy(out, d->witness.blind, sizeof(d->witness.blind));
    memcpy(out+4, d->links.blind, ACTIONS*sizeof(*out));
}

/* All values are different and none is zero. */
static int all_fresh(const ZkDigest *value, unsigned n)
{
    unsigned i, j;
    for (i = 0; i < n; ++i) {
        if (all_same(&value[i], sizeof(value[i]), 0))
            return 0;
        for (j = 0; j < i; ++j)
            if (same_digest(&value[i], &value[j]))
                return 0;
    }
    return 1;
}

static void secret_checks(const char *home)
{
    ZkDigest value[2*SECRETS];
    char path[SOURCE_PATH];
    memset(value, 0, sizeof(value));
    memset(&draft, 0, sizeof(draft));
    draft.witness = cold.witness;
    note_fault("S2 first draw", draw_secrets(random_source, &draft), AIR_OK);
    note("S2 one blinder for each action", draft.links.count == ACTIONS);
    copy_secrets(&draft, value);
    note("S2 the values are different and not zero", all_fresh(value, SECRETS));
    note_fault("S2 second draw", draw_secrets(random_source, &draft), AIR_OK);
    copy_secrets(&draft, value+SECRETS);
    note("S2 no value comes again", all_fresh(value, 2*SECRETS));
    note_fault("S2 an empty source", draw_secrets("/dev/null", &draft), AIR_ENTROPY);
    short_source(home, 127, path);
    note_fault("S2 a source with 127 bytes", draw_secrets(path, &draft), AIR_ENTROPY);
}

/* Slot 1 is no representative, so slot 2 has tag 1. */
static void tag_checks(void)
{
    static BuildGraph g;
    static AirReceipt r;
    static AirBlinders links;
    static AirTags tags;
    ZkDigest want[2];
    unsigned i;
    g.count = 3;
    g.key[2] = 2;
    links.count = 2;
    for (i = 0; i < 3; ++i) {
        memset(&links.blind[i], 0x11 + (int)i, sizeof(links.blind[i]));
        memset(&r.binding[i], 0x71 + (int)i, sizeof(r.binding[i]));
    }
    air_link_tag(&links.blind[0], &r.binding[0], &want[0]);
    air_link_tag(&links.blind[1], &r.binding[2], &want[1]);
    session_tags(&g, &r, &links, &tags);
    note("S3 two tags for three slots", tags.count == 2);
    note("S3 tag 0 is that of slot 0", same_digest(&tags.tag[0], &want[0]));
    note("S3 tag 1 is that of slot 2", same_digest(&tags.tag[1], &want[1]));
}

static AirError fill_draft(void)
{
    AirError e;
    memset(&draft, 0, sizeof(draft));
    e = session_witness(&cold.graph, &cold.run, &cold.cache, &cold.options,
                        &draft.choices, &draft.witness);
    if (!e)
        e = draw_secrets(random_source, &draft);
    if (!e)
        e = session_commit(&cold.graph, &cold.run, &draft.choices, &draft.witness,
                           &draft.statement, &draft.receipt);
    if (!e)
        session_tags(&cold.graph, &draft.receipt, &draft.links, &draft.tags);
    return e;
}

/* The row counts of the statement that was read back. m has the padded rows. */
static void shape_checks(const char *part)
{
    char text[96];
    AirError e = air_compile_session(&reread.plan, &reread.tags, circuit);
    int ok = !e && circuit->shape.used == 1232 && circuit->shape.m == 2048;
    snprintf(text, sizeof(text), "%s the relation of the statement", part);
    note_fault(text, e, AIR_OK);
    snprintf(text, sizeof(text), "%s 1232 used rows of 2048", part);
    note(text, ok);
    if (!ok)
        printf("  used %u, m %u\n", circuit->shape.used, circuit->shape.m);
}

static void statement_checks(void)
{
    SvBytes file = {NULL, 0};
    AirInitial root;
    AirError detail = AIR_OK;
    SvCode e = SV_FILE;
    size_t n = 0;
    memset(&root, 0x5a, sizeof(root));
    memset(&reread, 0, sizeof(reread));
    note_fault("S4 a complete draft", fill_draft(), AIR_OK);
    note_fault("S4 statement bytes", statement_bytes(&session.run, &draft, &file), AIR_OK);
    if (file.n > ROOT_FIELD) {
        n = zk_read(file.p + PLAN_AT);
        memcpy(file.p + file.n - ROOT_FIELD, root.digest.bytes, ROOT_FIELD);
        e = read_statement(&file, &reread, &detail);
    }
    note("S4 the reader of verify accepts", e == SV_OK);
    note("S4 length", !e && n && file.n == 88 + n + 32*ACTIONS);
    note("S4 run identifier", !e && same_digest(&reread.run, &session.run));
    note("S4 four tags", !e && reread.tags.count == ACTIONS && draft.tags.count == ACTIONS &&
         !memcmp(reread.tags.tag, draft.tags.tag, ACTIONS*sizeof(draft.tags.tag[0])));
    note("S4 no link", !e && !reread.linked);
    note("S4 main root", !e && same_digest(&reread.root.digest, &root.digest));
    note("S4 mode", !e && reread.plan.options.mode == AIR_DIGEST);
    note("S4 decisions", !e && decided(&reread.plan.options, AIR_RUN));
    shape_checks("S4");
    free(file.p);
}

/* The second root is not the first one. Thus a seal after a stop would change
   the digest. */
static void seal_checks(void)
{
    static SessionProof made;
    AirInitial root, other;
    AirSessionDigest first, late, kept;
    ZkDigest raw;
    AirError e = AIR_MEMORY;
    int ready;
    memset(&made, 0, sizeof(made));
    memset(&raw, 0, sizeof(raw));
    memset(&root, 0x5a, sizeof(root));
    memset(&other, 0x3c, sizeof(other));
    memset(&first, 0xa5, sizeof(first));
    memset(&late, 0xa5, sizeof(late));
    made.stop = &halt_flag;
    ready = !statement_bytes(&session.run, &draft, &made.statement) &&
            made.statement.n > ROOT_FIELD;
    if (ready)
        e = seal_statement(&made, &root, &first);
    note_fault("S5 the statement gets its root", e, AIR_OK);
    if (ready)
        raw = zk_raw_hash(made.statement.p, (ZkLength){made.statement.n});
    note("S5 the digest covers all bytes", ready && same_digest(&first.digest, &raw) &&
         same_digest(&made.digest.digest, &raw));
    note("S5 the root is at the end", ready && !made.stopped &&
         !memcmp(made.statement.p + made.statement.n - ROOT_FIELD, root.digest.bytes, ROOT_FIELD));

    kept = made.digest;
    halt_flag = 1;
    e = ready ? seal_statement(&made, &other, &late) : AIR_OK;
    halt_flag = 0;
    note("S5 a stop ends the proof", e != AIR_OK && made.stopped == 1);
    note("S5 a stop does not change the digest", ready &&
         same_digest(&made.digest.digest, &kept.digest) && all_same(&late, sizeof(late), 0xa5));

    if (ready)
        made.statement.p[0] ^= 1;
    e = ready ? seal_statement(&made, &root, &late) : AIR_OK;
    note_fault("S5 a changed magic byte", e, AIR_FORMAT);
    note("S5 a fault is not a stop", ready && !made.stopped);
    drop_proof(&made);
}

/* The bytes 0xa5 show that the function clears its output before a fault. */
static AirError try_proof(ProveMode mode, int stop)
{
    AirError e;
    memset(&proven, 0xa5, sizeof(proven));
    memset(given, 0, sizeof(given));
    given_count = 0;
    given_draft = NULL;
    draft_clear = 0;
    prover = mode;
    halt_flag = stop;
    e = session_prove(&session, &cold.graph, &cold.run, &cold.options, &proven);
    halt_flag = 0;
    proof_buffer = NULL;
    return e;
}

static void refusal_checks(void)
{
    AirError e;
    new_session(1);
    e = try_proof(PROVE_FAKE, 1);
    note("S6 a stop ends the proof", e != AIR_OK && proven.stopped == 1);
    note("S6 nothing is left", !proven.statement.p && !proven.proof.data);
    new_session(0);
    note_fault("S7 no complete inventory", try_proof(PROVE_FAKE, 0), AIR_WITNESS);
    note("S7 a fault is not a stop", !proven.stopped);
    note("S7 nothing is left", !proven.statement.p && !proven.proof.data);
}

/* The prover is not the real one here, but all the code around it is. */
static void success_checks(void)
{
    const SvBytes *file = &proven.statement;
    AirError detail = AIR_OK;
    SvCode code = SV_FILE;
    ZkDigest raw;
    size_t n = 0;
    memset(&raw, 0, sizeof(raw));
    memset(&reread, 0, sizeof(reread));
    new_session(1);
    note_fault("S8 one proof", try_proof(PROVE_FAKE, 0), AIR_OK);
    note("S8 no stop", !proven.stopped);
    if (file->p && file->n > PLAN_AT + 4) {
        n = zk_read(file->p + PLAN_AT);
        raw = zk_raw_hash(file->p, (ZkLength){file->n});
        code = read_statement(file, &reread, &detail);
    }
    note("S8 length", n && file->n == 88 + n + 32*ACTIONS);
    note("S8 the reader of verify accepts", code == SV_OK);
    note("S8 the digest covers all bytes", !code && same_digest(&proven.digest.digest, &raw) &&
         same_digest(&reread.digest.digest, &raw));
    note("S8 the root is at the end", !code && all_same(&proven.root, sizeof(proven.root), 0x5a) &&
         all_same(file->p + file->n - ROOT_FIELD, ROOT_FIELD, 0x5a));
    note("S8 the bytes of the proof", proven.proof.data && proven.proof.n == sizeof(fake_proof) &&
         !memcmp(proven.proof.data, fake_proof, sizeof(fake_proof)));
    note("S8 the prover gets fresh secrets", given_count == SECRETS && all_fresh(given, SECRETS));
    note("S8 the draft is clear when it is freed", draft_clear);
    drop_proof(&proven);
}

static void fault_checks(void)
{
    new_session(1);
    note_fault("S9 a fault of the prover", try_proof(PROVE_FAULT, 0), AIR_QUOTIENT);
    note("S9 a fault is not a stop", !proven.stopped);
    note("S9 nothing is left", !proven.statement.p && !proven.proof.data);
    note("S9 the draft is clear when it is freed", draft_clear);
}

/* The session files of one run, in the state directory of a new home. */
static void new_state(const char *base, BuildTree *tree)
{
    char home[sizeof(workspace)];
    Digest tool;
    new_home(base, home, &tool);
    NEED(tree_open(tree, home, TREE_BUILD) == FS_OK);
}

static const char *session_path(const char *kind)
{
    static char path[96];
    Digest id;
    air_hex(session.run, &id);
    snprintf(path, sizeof(path), "sessions/%s.%s", id.hex, kind);
    return path;
}

/* The number of names in a directory. A directory that is not there has none. */
static int names_in(int state, const char *path)
{
    int fd = openat(state, path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    DIR *list;
    if (fd < 0)
        return errno == ENOENT ? 0 : -1;
    list = fdopendir(fd);
    NEED(list);
    return count_names(list);
}

static int kind_mode(int state, const char *path, mode_t want)
{
    struct stat st;
    return !fstatat(state, path, &st, AT_SYMLINK_NOFOLLOW) && st.st_mode == want;
}

/* A regular file with mode 0600 and exactly these bytes. */
static int file_is(int state, const char *path, const void *p, size_t n)
{
    unsigned char *got = malloc(n + 1);
    int ok, fd = openat(state, path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    NEED(got);
    ok = fd >= 0 && kind_mode(state, path, S_IFREG | 0600) &&
         read(fd, got, n + 1) == (ssize_t)n && !memcmp(got, p, n);
    if (fd >= 0)
        close(fd);
    free(got);
    return ok;
}

/* The proof file has 48 bytes and then the proof. */
static int proof_is(int state, const ZkDigest *digest, const void *p, size_t n)
{
    unsigned char want[256] = "KILNPRF1\1\0\0";
    NEED(n < 256 && 48 + n <= sizeof(want));
    memcpy(want + 12, digest->bytes, 32);
    want[44] = (unsigned char)n;
    memcpy(want + 48, p, n);
    return file_is(state, session_path("proof"), want, 48 + n);
}

static unsigned char small_statement[] = "statement bytes of the test";
static unsigned char small_proof[] = "proof bytes of the test, not the same length";
static SessionProof small;

static int store_small(int state, int stop)
{
    Digest id;
    int ok;
    air_hex(session.run, &id);
    memset(&small, 0, sizeof(small));
    memset(&small.digest, 0x77, sizeof(small.digest));
    small.statement.p = small_statement;
    small.statement.n = sizeof(small_statement);
    small.proof.data = small_proof;
    small.proof.n = sizeof(small_proof);
    small.stop = &halt_flag;
    halt_flag = stop;
    ok = store_session(state, &id, &small);
    halt_flag = 0;
    return ok;
}

static int small_pair(int state)
{
    return file_is(state, session_path("statement"), small_statement, sizeof(small_statement)) &&
           proof_is(state, &small.digest.digest, small_proof, sizeof(small_proof));
}

static void store_checks(const char *base)
{
    BuildTree tree;
    int ok;
    new_state(base, &tree);
    ok = store_small(tree.state, 0);
    note("F1 the statement file", ok && file_is(tree.state, session_path("statement"),
                                                small_statement, sizeof(small_statement)));
    note("F1 the proof file", ok && proof_is(tree.state, &small.digest.digest, small_proof,
                                             sizeof(small_proof)));
    note("F1 two names in a private directory", ok && names_in(tree.state, "sessions") == 2 &&
         kind_mode(tree.state, "sessions", S_IFDIR | 0700));
    tree_close(&tree);

    new_state(base, &tree);
    ok = store_small(tree.state, 1);
    note("F2 a stop leaves no file", !ok && !names_in(tree.state, "sessions"));
    tree_close(&tree);

    new_state(base, &tree);
    NEED(!mkdirat(tree.state, "sessions", 0500));
    ok = store_small(tree.state, 0);
    note("F3 a directory with no write permission", !ok && !names_in(tree.state, "sessions"));
    NEED(!fchmodat(tree.state, "sessions", 0700, 0));
    tree_close(&tree);
}

/* Something is in the way, or a file of another run is there. */
static void place_checks(const char *base)
{
    static const char other[] = "sessions/other.proof";
    BuildTree tree;
    int ok;
    new_state(base, &tree);
    NEED(!mkdirat(tree.state, "sessions", 0700));
    NEED(!mkdirat(tree.state, session_path("proof"), 0700));
    ok = store_small(tree.state, 0);
    note("F4 without the proof there is no statement", !ok &&
         names_in(tree.state, "sessions") == 1 &&
         kind_mode(tree.state, session_path("proof"), S_IFDIR | 0700));
    tree_close(&tree);

    new_state(base, &tree);
    NEED(!mkdirat(tree.state, "sessions", 0700));
    put_bytes(tree.state, other, "other", 5);
    ok = store_small(tree.state, 0);
    note("F5 the file of another run stays", ok && small_pair(tree.state) &&
         names_in(tree.state, "sessions") == 3 && file_is(tree.state, other, "other", 5));
    tree_close(&tree);

    new_state(base, &tree);
    NEED(!mkdirat(tree.state, "elsewhere", 0700));
    NEED(!symlinkat("elsewhere", tree.state, "sessions"));
    ok = store_small(tree.state, 0);
    note("F6 a symbolic link is refused", !ok && !names_in(tree.state, "elsewhere"));
    tree_close(&tree);
}

static void reason_checks(void)
{
    AirError fault = AIR_OK;
    new_session(1);
    note("F7 a good run has no reason", no_proof(&session, &cold.graph, &cold.run, &fault) ==
         NP_NONE && fault == AIR_OK);
    new_session(0);
    note("F7 no complete inventory", no_proof(&session, &cold.graph, &cold.run, &fault) ==
         NP_PROVER && fault == AIR_WITNESS);
    new_session(1);
}

static const char build_reply[] = "reply;";

static void clear_calls(void)
{
    given_draft = NULL;
    sealed_size = 0;
    reply_size = -1;
    synced_size = -1;
    writes = prints = syncs = flushes = prover_calls = 0;
    points_seen = points_open = 0;
    write_event = call_event = print_held = end_marked = 0;
    inside = removals = 0;
    caught = caught_signal = caught_inside = caught_removals = 0;
    caught_size = -1;
    proof_buffer = statement_buffer = NULL;
    releases = statement_releases = 0;
}

/* SIGUSR1 is blocked before session_end. An empty mask after it is thus a fault.
   The action of SIGXFSZ has a flag and a mask, so that a new action with only the
   same handler is a fault too. A system can add a flag of its own, so the test
   reads that action back. */
static void watch_signals(struct sigaction *old, sigset_t *mask)
{
    struct sigaction mine, size;
    memset(&mine, 0, sizeof(mine));
    memset(&size, 0, sizeof(size));
    mine.sa_handler = take_signal;
    size.sa_handler = size_handler;
    size.sa_flags = SA_RESTART;
    sigemptyset(&mine.sa_mask);
    sigemptyset(&size.sa_mask);
    sigaddset(&size.sa_mask, SIGUSR2);
    sigemptyset(&case_mask);
    sigaddset(&case_mask, SIGUSR1);
    if (int_blocked)
        sigaddset(&case_mask, SIGINT);
    NEED(!sigaction(SIGINT, &mine, &old[0]) && !sigaction(SIGTERM, &mine, &old[1]));
    NEED(!sigaction(SIGXFSZ, &size, &old[2]) && !sigaction(SIGXFSZ, NULL, &case_size));
    NEED(!sigprocmask(SIG_SETMASK, &case_mask, mask));
    in_case = 1;
}

/* An interrupt that the case had blocked comes here, so after session_end. */
static void unwatch_signals(const struct sigaction *old, const sigset_t *mask)
{
    struct sigaction size;
    in_case = 0;
    mask_kept = mask_is(&case_mask);
    masks_lost += !mask_kept;
    NEED(!sigaction(SIGXFSZ, &old[2], &size));
    size_kept = size.sa_handler == size_handler && size.sa_flags == case_size.sa_flags &&
                sigismember(&size.sa_mask, SIGUSR2) == 1;
    sizes_lost += !size_kept;
    stores_open += points_open != 0;
    sigdelset(&case_mask, SIGINT);
    NEED(!sigprocmask(SIG_SETMASK, &case_mask, NULL));
    NEED(!sigprocmask(SIG_SETMASK, mask, NULL));
    NEED(!sigaction(SIGINT, &old[0], NULL) && !sigaction(SIGTERM, &old[1], NULL));
}

static void count_release(void)
{
    buffers += proof_buffer != NULL;
    misreleased += proof_buffer && releases != 1;
    statements += statement_buffer != NULL;
    statements_misreleased += statement_buffer && statement_releases != 1;
    proof_buffer = statement_buffer = NULL;
}

static int fail_recovery;

/* Only the recovery before the inventory fails. A retry would succeed. */
static FsCode watched_recover(BuildTree *tree)
{
    if (fail_recovery) {
        fail_recovery = 0;
        return FS_IO;
    }
    return cache_recover(tree);
}

static void recovery_check(const char *base)
{
    static PlanRequest plan;
    Invocation inv = {0};
    char home[sizeof(workspace)], build[8192], reply[512];
    Digest tool;
    FILE *out = tmpfile();
    int kept, status, ok;
    unsigned i;
    new_home(base, home, &tool);
    new_graph(&plan.graph, &tool, 0);
    plan.target = "diamond";
    for (i = 0; i < plan.graph.count; ++i)
        snprintf(plan.name[i], sizeof(plan.name[i]), "step%u", i);
    inv.op = FILE_BUILD;
    inv.session = 1;
    inv.root = home;
    inv.options.stop = &halt_flag;
    NEED(out && !fflush(stdout));
    kept = dup(STDOUT_FILENO);
    NEED(kept >= 0 && dup2(fileno(out), STDOUT_FILENO) == STDOUT_FILENO);
    clear_calls();
    fail_recovery = 1;
    status = plan_command(&plan, &inv);
    NEED(!fflush(stdout) && dup2(kept, STDOUT_FILENO) == STDOUT_FILENO && !close(kept));
    NEED(!fseek(out, 0, SEEK_SET) && fgets(build, sizeof(build), out));
    NEED(fgets(reply, sizeof(reply), out) && fgetc(out) == EOF && !ferror(out) && !fclose(out));
    ok = !fail_recovery && status == 1 &&
        strstr(build, "\"status\":\"Cache\",\"starts\":0,\"executed\":[],\"hit\":[]") &&
        strstr(reply, "\"reason\":\"RunFailed\",\"detail\":\"Cache\"");
    note("F30 one recovery fault blocks the run before inventory", ok);
    if (!ok)
        printf("  exit %d, %s  %s", status, build, reply);
}

/* The output of session_end goes to a file. The text before it stands for the
   reply of `build`. As in runcli.c, it is out before session_end starts. */
static int try_end(ProveMode mode, BuildTree *tree, char *text, size_t cap)
{
    SessionWork *w = malloc(sizeof(*w));
    struct sigaction old[3];
    sigset_t mask, reply;
    int status, kept, fd = openat(tree->state, "stdout", O_RDWR | O_CREAT | O_EXCL, 0600);
    ssize_t n;
    NEED(w && fd >= 0 && !fflush(stdout));
    kept = dup(STDOUT_FILENO);
    NEED(kept >= 0 && dup2(fd, STDOUT_FILENO) == STDOUT_FILENO);
    memcpy(w, &session, sizeof(*w));
    clear_calls();
    prover = mode;
    watch_signals(old, &mask);
    reply_begin(&reply);
    fputs(build_reply, stdout);
    reply_end(&reply);
    masks_lost += !mask_is(&case_mask);
    status = session_end(w, tree, &cold.graph, &cold.options, &cold.run, "Ok");
    end_marked = ferror(stdout) != 0;
    unwatch_signals(old, &mask);
    count_release();
    halt_flag = 0;
    after_write = WRITE_PLAIN;
    call_mode = CALL_PLAIN;
    clearerr(stdout);
    NEED(!fflush(stdout) && dup2(kept, STDOUT_FILENO) == STDOUT_FILENO && !close(kept));
    n = pread(fd, text, cap - 1, 0);
    NEED(n >= 0 && !close(fd));
    text[n] = 0;
    return status;
}

static int proof_line(const char *text)
{
    char want[512];
    ZkDigest raw = zk_raw_hash(sealed_file, (ZkLength){sealed_size});
    Digest id, digest;
    air_hex(session.run, &id);
    air_hex(raw, &digest);
    snprintf(want, sizeof(want), "%s{\"schema\":\"kiln-session-v1\",\"run\":\"%s\","
             "\"result\":\"Proof\",\"session\":\"%s\"}\n", build_reply, id.hex, digest.hex);
    return !strcmp(text, want);
}

/* AIR_OK stands for the detail null. */
static int reason_line(const char *text, const char *reason, AirError fault)
{
    char want[512];
    const char *quote = fault ? "\"" : "";
    Digest id;
    air_hex(session.run, &id);
    snprintf(want, sizeof(want), "%s{\"schema\":\"kiln-session-v1\",\"run\":\"%s\","
             "\"result\":\"NoProof\",\"reason\":\"%s\",\"detail\":%s%s%s}\n", build_reply,
             id.hex, reason, quote, fault ? air_error(fault) : "null", quote);
    return !strcmp(text, want);
}

/* A text that was cut has no line end, so the next result needs its own line. */
static void note_end(const char *name, int ok, int status, const char *text)
{
    note(name, ok);
    if (!ok)
        printf("  exit %d, %s\n", status, text);
}

static void refused_end(const char *base, const char *name, ProveMode mode, int status,
                        const char *reason, AirError fault)
{
    char text[512];
    BuildTree tree;
    int got;
    new_state(base, &tree);
    got = try_end(mode, &tree, text, sizeof(text));
    note_end(name, got == status && reason_line(text, reason, fault) &&
             !names_in(tree.state, "sessions"), got, text);
    tree_close(&tree);
}

static void end_checks(const char *base)
{
    char text[512];
    BuildTree tree;
    int status;
    new_session(1);
    new_state(base, &tree);
    status = try_end(PROVE_FAKE, &tree, text, sizeof(text));
    note_end("F8 exit 0 and the line of the proof", !status && proof_line(text), status, text);
    note("F8 the statement file", sealed_size && file_is(tree.state, session_path("statement"),
                                                         sealed_file, sealed_size));
    note("F8 the proof file", sealed_size && proof_is(tree.state, &sealed_digest, fake_proof,
                                                      sizeof(fake_proof)));
    note("F8 two names", names_in(tree.state, "sessions") == 2);
    note("F8 the build reply is out before the proof", reply_size == sizeof(build_reply) - 1);
    tree_close(&tree);

    refused_end(base, "F9 a fault of the prover", PROVE_FAULT, 1, "ProverFault", AIR_QUOTIENT);
    refused_end(base, "F10 a stop in the prover", PROVE_STOP, 130, "ProofInterrupted", AIR_OK);
    refused_end(base, "F11 the verifier refuses", PROVE_REFUSED, 1, "ProverFault", AIR_FORMAT);

    new_state(base, &tree);
    NEED(!mkdirat(tree.state, "sessions", 0500));
    status = try_end(PROVE_FAKE, &tree, text, sizeof(text));
    note_end("F12 the files cannot be written", status == 1 &&
             reason_line(text, "StoreFault", AIR_OK) && !names_in(tree.state, "sessions"),
             status, text);
    NEED(!fchmodat(tree.state, "sessions", 0700, 0));
    tree_close(&tree);
}

static int pair_there(int state)
{
    return sealed_size && names_in(state, "sessions") == 2 &&
           file_is(state, session_path("statement"), sealed_file, sealed_size) &&
           proof_is(state, &sealed_digest, fake_proof, sizeof(fake_proof));
}

/* Neither a leftover file nor an earlier pair belongs to this write. */
static void occupied_checks(const char *base)
{
    BuildTree tree;
    char text[512];
    int got;
    new_state(base, &tree);
    NEED(!mkdirat(tree.state, "sessions", 0700));
    put_bytes(tree.state, session_path("proof"), "old proof", 9);
    call_mode = CALL_SYNC_FAULT;
    got = try_end(PROVE_FAKE, &tree, text, sizeof(text));
    note_end("F29 an old proof cannot complete a failed write", got == 1 &&
             reason_line(text, "StoreFault", AIR_OK) && names_in(tree.state, "sessions") == 1 &&
             file_is(tree.state, session_path("proof"), "old proof", 9), got, text);
    tree_close(&tree);

    new_state(base, &tree);
    NEED(!mkdirat(tree.state, "sessions", 0700));
    put_bytes(tree.state, session_path("statement"), "old", 3);
    note("F29 a stop keeps the old statement", !store_small(tree.state, 1) &&
         names_in(tree.state, "sessions") == 1 &&
         file_is(tree.state, session_path("statement"), "old", 3));
    tree_close(&tree);

    new_state(base, &tree);
    NEED(store_small(tree.state, 0));
    got = try_end(PROVE_FAKE, &tree, text, sizeof(text));
    note_end("F29 a second store keeps the first pair", got == 1 &&
             reason_line(text, "StoreFault", AIR_OK) && names_in(tree.state, "sessions") == 2 &&
             small_pair(tree.state), got, text);
    tree_close(&tree);
}

/* After the rename of the proof file nothing changes the result. */
static void late_end(const char *base, const char *name, WriteMode event)
{
    char text[512];
    BuildTree tree;
    int got;
    new_state(base, &tree);
    after_write = event;
    got = try_end(PROVE_FAKE, &tree, text, sizeof(text));
    note_end(name, write_event && !got && proof_line(text) && pair_there(tree.state), got, text);
    tree_close(&tree);
}

/* An event between the two files or after them. */
static void write_checks(const char *base)
{
    char text[512];
    BuildTree tree;
    int got;
    after_write = WRITE_STOP;
    refused_end(base, "F13 a stop after the statement file", PROVE_FAKE, 130,
                "ProofInterrupted", AIR_OK);
    late_end(base, "F14 a stop after the proof file", WRITE_LATE_STOP);
    late_end(base, "F15 a fault after the rename of the proof file", WRITE_LATE_FAULT);

    new_state(base, &tree);
    after_write = WRITE_LOCK;
    got = try_end(PROVE_FAKE, &tree, text, sizeof(text));
    note_end("F16 a statement that cannot be removed stays", got == 1 &&
             reason_line(text, "StoreFault", AIR_OK) && sealed_size &&
             names_in(tree.state, "sessions") == 1 &&
             file_is(tree.state, session_path("statement"), sealed_file, sealed_size), got, text);
    NEED(!fchmodat(tree.state, "sessions", 0700, 0));
    tree_close(&tree);
}

/* The signal came in the watched call, and its handler ran only after that call. */
static int signal_waits(int sig)
{
    return call_event && caught == 1 && caught_signal == sig && !caught_inside;
}

/* An interrupt in the flush after the session line. */
static void line_checks(const char *base, const char *name, const char *print, ProveMode mode)
{
    char text[512];
    BuildTree tree;
    int got, line;
    new_state(base, &tree);
    call_mode = CALL_LINE_INT;
    got = try_end(mode, &tree, text, sizeof(text));
    line = mode == PROVE_FAKE ? !got && proof_line(text) && pair_there(tree.state) :
           got == 1 && reason_line(text, "ProverFault", AIR_QUOTIENT);
    note_end(name, line && signal_waits(SIGINT) && caught_size == (long)strlen(text), got, text);
    note(print, print_held);
    tree_close(&tree);
}

/* The proof file is in its place, so the fault does not change the result. main.c
   sees the mark and gives the exit 2. */
static void line_fault_checks(const char *base)
{
    char text[512];
    BuildTree tree;
    int got;
    new_state(base, &tree);
    call_mode = CALL_LINE_FAULT;
    got = try_end(PROVE_FAKE, &tree, text, sizeof(text));
    note_end("F26 a fault of the flush after the session line", call_event && !got &&
             proof_line(text) && pair_there(tree.state), got, text);
    note("F26 the mark of stdout stays", end_marked);
    tree_close(&tree);
}

static void flush_checks(const char *base)
{
    call_mode = CALL_FLUSH_FAULT;
    refused_end(base, "F17 a fault of the first flush", PROVE_FAKE, 1, "StoreFault", AIR_OK);
    note("F17 then the prover is not called", call_event && !prover_calls);
    call_mode = CALL_FLUSH_OLD_FAULT;
    refused_end(base, "F17 a fault of a write before the first flush", PROVE_FAKE, 1,
                "StoreFault", AIR_OK);
    note("F17 then the prover is not called too", call_event && !prover_calls);

    line_checks(base, "F18 an interrupt waits for the line of the proof",
                "F18 SIGINT is blocked before the line of the proof", PROVE_FAKE);
    line_checks(base, "F18 an interrupt waits for the line with no proof",
                "F18 SIGINT is blocked before the line with no proof", PROVE_FAULT);

    call_mode = CALL_FLUSH_INT;
    refused_end(base, "F19 an interrupt in the first flush", PROVE_FAKE, 130,
                "ProofInterrupted", AIR_OK);
    note("F19 it waits for the whole build reply", signal_waits(SIGINT) &&
         caught_size == (long)sizeof(build_reply) - 1);
    note("F19 the prover is not called", call_event && !prover_calls);
}

/* SESSION.md: the header of the proof file has 48 bytes. */
static int whole_proof_synced(void)
{
    return call_event && synced_size == 48 + (long)sizeof(fake_proof);
}

static void sync_checks(const char *base)
{
    char text[512];
    BuildTree tree;
    int got;
    new_state(base, &tree);
    call_mode = CALL_PROOF_TERM;
    got = try_end(PROVE_FAKE, &tree, text, sizeof(text));
    note_end("F20 SIGTERM in the call that writes the proof file", !got && proof_line(text) &&
             pair_there(tree.state), got, text);
    note("F20 SIGTERM waits for the end of that call", signal_waits(SIGTERM));
    tree_close(&tree);

    call_mode = CALL_SYNC_INT;
    refused_end(base, "F21 an interrupt in the fsync of the proof file", PROVE_FAKE, 130,
                "ProofInterrupted", AIR_OK);
    note("F21 the fsync is after the last byte", whole_proof_synced());
    note("F21 the interrupt waits for the end of the store", signal_waits(SIGINT) &&
         caught_removals == 1);
    call_mode = CALL_SYNC_FAULT;
    refused_end(base, "F22 a fault of the fsync of the proof file", PROVE_FAKE, 1,
                "StoreFault", AIR_OK);
    note("F22 the fsync is after the last byte", whole_proof_synced());
    call_mode = CALL_SYNC_TERM;
    refused_end(base, "F22 SIGTERM and a fault in that fsync", PROVE_FAKE, 1,
                "StoreFault", AIR_OK);
    note("F22 SIGTERM waits for the removal of the statement", signal_waits(SIGTERM) &&
         caught_removals == 1);
}

/* The caller of langc can block SIGINT. Its handler then does not run, so an
   interrupt does not count and the proof is not lost. */
static void blocked_checks(const char *base)
{
    char text[512];
    BuildTree tree;
    int got;
    new_state(base, &tree);
    call_mode = CALL_SYNC_INT;
    int_blocked = 1;
    got = try_end(PROVE_FAKE, &tree, text, sizeof(text));
    int_blocked = 0;
    note_end("F28 an interrupt that the process had blocked", !got && proof_line(text) &&
             pair_there(tree.state), got, text);
    note("F28 it comes after the command", signal_waits(SIGINT));
    tree_close(&tree);
}

/* The first case stores the two files. The second one removes the statement. */
static void mask_checks(const char *base)
{
    static const char *const point[] = {
        "F24 the mask in the fsync of the statement file",
        "F24 the mask in the fsync of the proof file",
        "F24 the mask after the write of the statement file",
        "F24 the mask after the write of the proof file"
    };
    char text[512];
    BuildTree tree;
    unsigned i;
    int got;
    new_state(base, &tree);
    got = try_end(PROVE_FAKE, &tree, text, sizeof(text));
    note_end("F24 a store with no fault", !got && proof_line(text) && pair_there(tree.state) &&
             points_seen == (AT_SYNC | AT_PROOF_SYNC | AT_WRITE | AT_PROOF_WRITE), got, text);
    for (i = 0; i < sizeof(point)/sizeof(point[0]); ++i)
        note(point[i], (points_seen & ~points_open) >> i & 1);
    note("F24 the mask comes back", mask_kept);
    note("F24 the action of SIGXFSZ comes back", size_kept);
    tree_close(&tree);

    call_mode = CALL_SYNC_FAULT;
    refused_end(base, "F24 a store with a fault", PROVE_FAKE, 1, "StoreFault", AIR_OK);
    note("F24 the mask in the removal of the statement",
         (points_seen & ~points_open & AT_REMOVE) != 0);
    note("F24 the mask comes back after a fault", mask_kept);
    note("F24 the action of SIGXFSZ comes back after a fault", size_kept);
}

/* SIGXFSZ has its default action here, which ends the process. So session_end
   runs in a child. A child that a signal ends has the exit -SIGNAL here. */
static void limit_end(const char *base, const char *name, CallMode mode)
{
    char text[512];
    BuildTree tree;
    int got, fd, end = 0;
    ssize_t n;
    pid_t child;
    new_state(base, &tree);
    NEED(!fflush(stdout));
    child = fork();
    NEED(child >= 0);
    if (!child) {
        call_mode = mode;
        size_handler = SIG_DFL;
        got = try_end(PROVE_FAKE, &tree, text, sizeof(text));
        fflush(stdout);
        _exit(got);
    }
    NEED(waitpid(child, &end, 0) == child);
    got = WIFEXITED(end) ? WEXITSTATUS(end) : -WTERMSIG(end);
    fd = openat(tree.state, "stdout", O_RDONLY | O_CLOEXEC);
    NEED(fd >= 0);
    n = pread(fd, text, sizeof(text) - 1, 0);
    NEED(n >= 0 && !close(fd));
    text[n] = 0;
    note_end(name, got == 1 && reason_line(text, "StoreFault", AIR_OK) &&
             !names_in(tree.state, "sessions"), got, text);
    tree_close(&tree);
}

static void limit_checks(const char *base)
{
    limit_end(base, "F25 the statement file is above the file size limit", CALL_STATEMENT_LIMIT);
    limit_end(base, "F25 the proof file is above the file size limit", CALL_PROOF_LIMIT);
}

/* These look at all calls of try_end in this process, thus not at F25. A proof
   buffer is in F8, F10 to F16, F18, F20, F21, F26, F28 and two times in F22 and in
   F24 and F29. A statement buffer is in the same cases, in F9 and in the other case of F18.
   The prover runs for minutes, so it must not hold a signal. */
static void total_checks(void)
{
    note("F20 each case keeps the mask of the process", !masks_lost);
    note("F20 the prover has the mask of the process", !prover_masks);
    note("F23 each proof buffer is released one time", buffers >= 19 && !misreleased);
    note("F24 each case holds the signals in the store", !stores_open);
    note("F24 each case keeps the action of SIGXFSZ", !sizes_lost);
    note("F27 each statement buffer is released one time", statements >= 21 &&
         !statements_misreleased);
}

static void name_digest(const ZkDigest *digest, SvProof *p)
{
    p->session = *digest;
    p->bytes = proven.proof.data;
    p->n = proven.proof.n;
}

static void note_code(const char *part, const char *name, SvCode got, SvCode want)
{
    char text[96];
    snprintf(text, sizeof(text), "%s%s", part, name);
    note(text, got == want);
    if (got != want)
        printf("  got %s, not %s\n", code_text(got), code_text(want));
}

/* The proof file can name the old digest or that of the changed statement. */
static void changed_statement(const char *part, size_t at)
{
    static SvStatement other;
    AirError detail = AIR_OK;
    SvProof proof;
    SvCode e;
    name_digest(&proven.digest.digest, &proof);
    memset(&other, 0, sizeof(other));
    proven.statement.p[at] ^= 1;
    e = read_statement(&proven.statement, &other, &detail);
    proven.statement.p[at] ^= 1;
    note_code(part, " is read", e, SV_OK);
    if (!e)
        e = check_pair(&proof, &other, NULL, &detail);
    note_code(part, " with the old digest", e, SV_STATEMENT);
    name_digest(&other.digest.digest, &proof);
    note_code(part, " with the new digest", check_pair(&proof, &other, NULL, &detail), SV_PROOF);
}

static int holds(const unsigned char *data, size_t n, const ZkDigest *value)
{
    size_t i;
    for (i = 0; i + sizeof(value->bytes) <= n; ++i)
        if (!memcmp(data + i, value->bytes, sizeof(value->bytes)))
            return 1;
    return 0;
}

static void hidden_secrets(void)
{
    unsigned i, found = 0;
    for (i = 0; i < SECRETS; ++i)
        found += holds(proven.statement.p, proven.statement.n, &given[i]) ||
                 holds(proven.proof.data, proven.proof.n, &given[i]);
    note("P6 the secrets are those of the draw", given_count == SECRETS &&
         all_fresh(given, SECRETS));
    note("P6 the search finds a tag", holds(proven.statement.p, proven.statement.n,
                                           &reread.tags.tag[ACTIONS-1]));
    note("P6 no secret is in the bytes", !found);
    note("P6 the draft is clear when it is freed", draft_clear);
}

static void proof_checks(void)
{
    AirError e, detail = AIR_OK;
    SvProof proof;
    SvCode code;
    size_t n;
    new_session(1);
    memset(&reread, 0, sizeof(reread));
    e = try_proof(PROVE_REAL, 0);
    note_fault("P1 one proof", e, AIR_OK);
    note("P1 the statement and the proof stay", !e && proven.statement.p && proven.proof.data);
    if (e || !proven.statement.p || !proven.proof.data)
        return;
    n = zk_read(proven.statement.p + PLAN_AT);
    name_digest(&proven.digest.digest, &proof);
    code = read_statement(&proven.statement, &reread, &detail);
    note_code("P2", " the statement is read", code, SV_OK);
    if (!code)
        code = check_pair(&proof, &reread, NULL, &detail);
    note_code("P2", " verify accepts the pair", code, SV_OK);
    shape_checks("P3");
    changed_statement("P4 the run identifier", RUN_AT);
    changed_statement("P4 a tag", PLAN_AT + 4 + n + 4);
    changed_statement("P4 the main root", proven.statement.n - ROOT_FIELD);
    proven.proof.data[proven.proof.n/2] ^= 1;
    note_code("P5", " a changed bit in the proof", check_pair(&proof, &reread, NULL, &detail),
              SV_PROOF);
    proven.proof.data[proven.proof.n/2] ^= 1;
    hidden_secrets();
    drop_proof(&proven);
}

static int report(void)
{
    free(circuit);
    free(main_rows);
    free(lookups);
    printf("s12 session witness: %s (%u checks, %u failed)\n",
           missed ? "FAIL" : "ok", noted, missed);
    return missed != 0;
}

#undef main
int main(int argc, char **argv)
{
    char home[sizeof(workspace)];
    BuildGraph graph;
    Digest tool;
    unsigned i, blinded = 0;
    int slow = argc == 3 && !strcmp(argv[2], "proof");
    if (argc && !strcmp(argv[0], "/tools/pair"))
        return pair_tool(argc, argv);
    NEED(argc == 2 || slow);
    circuit = calloc(1, sizeof(*circuit));
    main_rows = calloc(AIR_ROWS_MAX, sizeof(*main_rows));
    lookups = calloc(AIR_ROWS_MAX, sizeof(*lookups));
    NEED(circuit && main_rows && lookups);

    if (!slow)
        recovery_check(argv[1]);
    new_home(argv[1], home, &tool);
    new_graph(&graph, &tool, 0);
    run_trip(home, &graph, 0, 0, &cold);
    if (slow) {
        proof_checks();
        return report();
    }
    note("W1 the run starts each action", cold.run.executed == ALL && !cold.run.hits);
    note("W1 decisions", decided(&cold.choices, AIR_RUN));
    note("W1 no entry", !cold.cache.count && !valid_entries(&cold.witness));
    note("W1 digests of the files", files_hold(&cold.witness, texts, FILES));
    note("W1 visits", !strcmp(cold.witness.visits, cold.run.visits) && cold.run.visits[0]);
    note_fault("W1 commit", cold.fault, AIR_OK);
    note("W1 rows", rows_hold(&cold));
    note("W8 mode, force and repeat", !cold.fault && cold.statement.options.mode == AIR_DIGEST &&
         !cold.statement.options.force && !cold.statement.options.repeat);
    note("W8 decisions in the statement", decided(&cold.statement.options, AIR_RUN));

    run_trip(home, &graph, 0, 0, &warm);
    note("W2 each action is a hit", warm.run.hits == ALL && !warm.run.executed);
    note("W2 decisions", decided(&warm.choices, AIR_HIT));
    note("W2 all entries", warm.cache.count == ACTIONS && list_kept(&warm));
    note("W2 bindings", bindings_kept(&warm.witness, &cold.receipt));
    note_fault("W2 commit", warm.fault, AIR_OK);
    note("W2 rows", rows_hold(&warm));

    run_trip(home, &graph, 1, 1, &again);
    note("W3 the run starts each action", again.run.executed == ALL && !again.run.hits);
    note("W3 decisions", decided(&again.choices, AIR_REPEAT));
    note("W3 all entries", again.cache.count == ACTIONS && list_kept(&again));
    note_fault("W3 commit", again.fault, AIR_OK);
    note("W3 force and repeat", again.statement.options.force == 1 &&
         again.statement.options.repeat == 1);
    note("W3 rows", rows_hold(&again));

    run_trip(home, &graph, 0, 1, &mixed);
    note("W3 a hit with repeat stays a hit", mixed.run.hits == ALL &&
         decided(&mixed.choices, AIR_HIT));
    note_fault("W3 commit of the hits", mixed.fault, AIR_OK);
    edit_checks(home, &graph);

    new_home(argv[1], home, &tool);
    new_graph(&graph, &tool, 1);
    run_trip(home, &graph, 0, 0, &twin);
    note("W4 slot 4 has no decision", twin.graph.count == ACTIONS+1 &&
         decided(&twin.choices, AIR_RUN));
    note_fault("W4 commit", twin.fault, AIR_OK);
    note("W4 rows", rows_hold(&twin));
    pair_checks(argv[1]);
    choice_checks(argv[1]);

    wrong_digests();
    wrong_lists();
    for (i = 0; i < sizeof(cold.witness.blind); ++i)
        blinded |= ((const unsigned char *)cold.witness.blind)[i];
    note("the blinders are zero", !cold.fault && !blinded);

    new_session(1);
    random_checks(home);
    secret_checks(home);
    tag_checks();
    statement_checks();
    seal_checks();
    refusal_checks();
    success_checks();
    fault_checks();
    store_checks(argv[1]);
    place_checks(argv[1]);
    reason_checks();
    end_checks(argv[1]);
    occupied_checks(argv[1]);
    write_checks(argv[1]);
    flush_checks(argv[1]);
    line_fault_checks(argv[1]);
    sync_checks(argv[1]);
    blocked_checks(argv[1]);
    mask_checks(argv[1]);
    limit_checks(argv[1]);
    total_checks();
    return report();
}
