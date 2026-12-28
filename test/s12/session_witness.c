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
static FsCode watched_read(int root, const char *path, void *bytes, unsigned cap, unsigned *used);
static FsCode watched_recover(BuildTree *tree);
static void watched_free(void *p);
static int watched_flush(FILE *out);
static int watched_sync(int fd);
static int watched_link(int from, const char *old, int to, const char *name, int flags);
static int watched_unlink(int root, const char *path, int flags);
static int watched_mask(int how, const sigset_t *set, sigset_t *old);
static void note_print(void);
#define air_prove_session watched_prove
#define air_verify_session watched_verify
#define fs_atomic watched_atomic
#define fs_remove watched_remove
#define fs_read watched_read
#define cache_recover watched_recover
#define free watched_free
#define fflush watched_flush
#define fsync watched_sync
#define linkat watched_link
#define unlinkat watched_unlink
#define sigprocmask watched_mask
#define printf(...) (note_print(), printf(__VA_ARGS__))
#include "../../src/runproof.c"
#undef printf
#undef sigprocmask
#undef unlinkat
#undef linkat
#undef fsync
#undef fflush
#undef free
#undef fs_read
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
static Trip cold, warm, again, mixed, partial, restored, twin, doubled, picked, spoiled, early;
static Trip linked;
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

static int holds(const unsigned char *data, size_t n, const ZkDigest *value)
{
    size_t i;
    for (i = 0; i + sizeof(value->bytes) <= n; ++i)
        if (!memcmp(data + i, value->bytes, sizeof(value->bytes)))
            return 1;
    return 0;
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

/* Two hits after a repeated action. Their entries come from other slots of the
   maker, and those slots are not in order. */
enum { LINKS = 2, LINKED_TAGS = 3, LINK_BYTES = 72 };
static const unsigned hit_slot[LINKS] = {2, 3}, maker_slot[LINKS] = {5, 0};
static LinkEntry maker[LINKS];
static const unsigned char *given_work;
static int work_clear; /* 1 only if it had no blinder of MAKER at the call of free */

/* What happens in one watched call. FLUSH is the flush of the build reply, LINE
   the flush after the session line, PROOF the call that writes the proof file
   and SYNC the fsync of that file. OLD_FAULT is a fault of an earlier write:
   only the mark of stdout shows it. SYNC_TERM is SIGTERM and then a fault. LIMIT
   is a file size limit in the call that writes the file of that name, for ENTRY
   in the first call for a link entry. RENAMED_INT is SIGINT after the rename of
   the proof file. */
typedef enum {
    CALL_PLAIN, CALL_FLUSH_FAULT, CALL_FLUSH_OLD_FAULT, CALL_FLUSH_INT, CALL_LINE_INT,
    CALL_LINE_FAULT, CALL_PROOF_TERM, CALL_SYNC_INT, CALL_SYNC_FAULT, CALL_SYNC_TERM,
    CALL_STATEMENT_LIMIT, CALL_PROOF_LIMIT, CALL_ENTRY_LIMIT, CALL_RENAMED_INT
} CallMode;

/* The points in the store where the test reads the mask. The last four are those of
   `verify`. */
enum {
    AT_SYNC = 1, AT_PROOF_SYNC = 2, AT_WRITE = 4, AT_PROOF_WRITE = 8, AT_REMOVE = 16,
    AT_ENTRY = 32, AT_RECORD_SYNC = 64, AT_LINK = 128, AT_UNLINK = 256, AT_DIR_SYNC = 512
};

static CallMode call_mode;
static int call_event; /* 1 only if the event of call_mode did happen */
static unsigned prover_calls, prints, syncs, flushes;
static unsigned points_seen, points_open; /* OPEN: the mask was not the one of the store */
static unsigned stores_open;
static int end_marked; /* 1 only if stdout had the mark of a fault after session_end */
static int print_held; /* 1 only if SIGINT was blocked at the first print call */
static long synced_size; /* the size of the proof file at its fsync */
static volatile sig_atomic_t inside, removals;
static volatile sig_atomic_t writes; /* good writes of the two files and the link entries */
static unsigned entry_calls; /* writes of a link entry, also those with a fault */
static volatile sig_atomic_t caught, caught_signal, caught_inside, caught_removals, caught_writes;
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
    caught_writes = writes;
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

/* The calls of `verify` that the test sees. A letter stands for each of them. */
enum {
    ON_PROOF = 'V', ON_SYNC = 'F', ON_LINK = 'L', ON_UNLINK = 'U', ON_DIR_SYNC = 'D',
    ON_PRINT = 'P', ON_FLUSH = 'W', ON_MASK = 'M'
};

/* What a different process gives the name of the record during step 7. */
typedef enum { RIVAL_NONE, RIVAL_RECORD, RIVAL_DAMAGED, RIVAL_DIR } Rival;

/* What happens in one run of `verify`. The signal comes after the real work of its
   call, but before the flush of stdout and before the mask of reply_begin. A call with
   a fault does no work. LIMITED is a file size limit from the end of step 7 to the call
   of unlinkat. */
typedef struct {
    char sig_at;
    int sig;
    char fault_at;
    Rival rival;
    int refused; /* step 7 refuses the proof */
    int limited;
} VerifyEvent;

static const VerifyEvent *verify_run; /* NULL outside air_verify_files */
static char calls_seen[16]; /* the letters in the order of the calls */
static unsigned struck;     /* the events that did happen */
static unsigned strays;     /* calls with another file, digest or DIR than the run has */
static struct stat record_file, record_dir; /* the file of the first fsync, and DIR */
static char temporary[64];  /* the source of the last link */
static char stayed[64];     /* a temporary file of an earlier run in DIR, with the record of A */
static int files_left;      /* descriptors that the last run did not close */
static struct rlimit full_size;

static void see_call(char call)
{
    size_t n = strlen(calls_seen);
    if (n + 1 < sizeof(calls_seen))
        calls_seen[n] = call;
    else
        ++strays;
}

static void strike(char call)
{
    if (verify_run->sig_at != call)
        return;
    ++struck;
    NEED(!raise(verify_run->sig));
}

static int fails(char call, int code)
{
    if (verify_run->fault_at != call)
        return 0;
    ++struck;
    errno = code;
    return 1;
}

static int one_file(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino;
}

/* The first call is for the record with all its bytes, the second one for DIR. */
static int verify_sync(int fd)
{
    struct stat st;
    int end, first = !syncs++;
    char call = first ? ON_SYNC : ON_DIR_SYNC;
    note_store(first ? AT_RECORD_SYNC : AT_DIR_SYNC);
    see_call(call);
    NEED(!fstat(fd, &st));
    if (first)
        record_file = st;
    strays += first ? !S_ISREG(st.st_mode) || st.st_size != SV_RECORD_BYTES :
              syncs != 2 || !one_file(&st, &record_dir);
    if (fails(call, EIO))
        return -1;
    end = fsync(fd);
    strike(call);
    return end;
}

static int watched_link(int from, const char *old, int to, const char *name, int flags)
{
    struct stat st;
    int end;
    note_store(AT_LINK);
    see_call(ON_LINK);
    strays += fstatat(from, old, &st, AT_SYMLINK_NOFOLLOW) || !one_file(&st, &record_file);
    snprintf(temporary, sizeof(temporary), "%s", old);
    if (fails(ON_LINK, EPERM))
        return -1;
    end = linkat(from, old, to, name, flags);
    strike(ON_LINK);
    return end;
}

static int watched_unlink(int root, const char *path, int flags)
{
    note_store(AT_UNLINK);
    see_call(ON_UNLINK);
    if (verify_run->limited) {
        ++struck;
        NEED(!setrlimit(RLIMIT_FSIZE, &full_size));
    }
    return fails(ON_UNLINK, EIO) ? -1 : unlinkat(root, path, flags);
}

/* The set of reply_begin has SIGINT and not SIGTERM. That of the store has the two. */
static int watched_mask(int how, const sigset_t *set, sigset_t *old)
{
    if (verify_run && how == SIG_BLOCK && sigismember(set, SIGINT) == 1 &&
        !sigismember(set, SIGTERM))
        strike(ON_MASK);
    return sigprocmask(how, set, old);
}

static void note_print(void)
{
    sigset_t now;
    if (prints++)
        return;
    if (verify_run)
        see_call(ON_PRINT);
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
    if (verify_run)
        strike(ON_FLUSH);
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

/* In `build` the second call is that of the proof file. */
static int watched_sync(int fd)
{
    struct stat st;
    int end;
    if (verify_run)
        return verify_sync(fd);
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

static AirError verify_proof(const AirSessionDigest *digest, const unsigned char *data, size_t n);

/* The fake one accepts only the proof, the root and the digest of the fake prover. */
static AirError watched_verify(const AirStatement *s, const AirTags *tags,
                               const AirSessionDigest *session, const AirInitial *first,
                               const unsigned char *data, size_t n)
{
    if (verify_run)
        return verify_proof(session, data, n);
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
    int entry = !strncmp(path, "links/", 6);
    int limited = entry ? call_mode == CALL_ENTRY_LIMIT && !entry_calls :
                  call_mode == (writes ? CALL_PROOF_LIMIT : CALL_STATEMENT_LIMIT);
    int at = after_write == WRITE_STOP || after_write == WRITE_LOCK ? 1 : 2;
    entry_calls += entry;
    if (call_mode == CALL_PROOF_TERM && writes == 1)
        raise_inside(SIGTERM);
    if (limited)
        limit_files(&old);
    code = fs_atomic(root, path, mode, write_file, arg);
    if (limited)
        NEED(!setrlimit(RLIMIT_FSIZE, &old));
    if (call_mode == CALL_RENAMED_INT && writes == 1 && code == FS_OK)
        raise_inside(SIGINT);
    note_store(entry ? AT_ENTRY : writes ? AT_PROOF_WRITE : AT_WRITE);
    inside = 0;
    if (code != FS_OK || ++writes != at || after_write == WRITE_PLAIN)
        return code;
    write_event = 1;
    halt_flag |= after_write == WRITE_STOP || after_write == WRITE_LATE_STOP;
    if (after_write == WRITE_LOCK)
        NEED(!fchmodat(root, "sessions", 0500, 0));
    return after_write == WRITE_LATE_FAULT ? FS_IO : FS_OK;
}

/* What the buffer of fs_read has before the call, or NULL. */
static const unsigned char *old_bytes;

static FsCode watched_read(int root, const char *path, void *bytes, unsigned cap, unsigned *used)
{
    if (old_bytes)
        memcpy(bytes, old_bytes, cap);
    return fs_read(root, path, bytes, cap, used);
}

static void watched_free(void *p)
{
    if (p && p == (const void *)given_draft) {
        draft_clear = all_same(p, sizeof(SessionDraft), 0);
        given_draft = NULL;
    }
    if (p && p == (const void *)given_work) {
        work_clear = !holds(p, sizeof(SessionWork), &maker[0].blind) &&
                     !holds(p, sizeof(SessionWork), &maker[1].blind);
        given_work = NULL;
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

/* A link entry of docs/SESSION.md, from slot 7 of its maker. OpenSSL gives the
   same H for the first 172 bytes. The last byte of H is zero. So in a buffer that
   was clear, only the length shows that the last byte of the file is absent. */
static const unsigned char good_entry[204] = {
    'K', 'I', 'L', 'N', 'L', 'N', 'K', '1',
    0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf,
    0xb0, 0xb1, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xbb, 0xbc, 0xbd, 0xbe, 0xbf,
    0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x4b, 0x4c, 0x4d, 0x4e, 0x4f,
    0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f,
    0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10,
    0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x00, 0x12,
    0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x6b, 0x6c, 0x6d, 0x6e, 0x6f,
    0x70, 0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x7b, 0x7c, 0x7d, 0x7e, 0x7f,
    7, 0, 0, 0,
    0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xcb, 0xcc, 0xcd, 0xce, 0xcf,
    0xd0, 0xd1, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xdb, 0xdc, 0xdd, 0xde, 0xdf,
    0x22, 0xb3, 0x19, 0xd6, 0x90, 0x14, 0x2a, 0x4d, 0x48, 0x5b, 0x6e, 0xa3, 0x8b, 0x68, 0x6d, 0x64,
    0xa5, 0xe5, 0x29, 0xc9, 0xf4, 0xa3, 0xcd, 0xa4, 0x99, 0xa4, 0x8e, 0xf3, 0x07, 0x27, 0x50, 0x00
};

/* Where the fields of an entry start. ENTRY_MOST is the longest file of a case. */
enum {
    ENTRY_KEY = 8, ENTRY_BINDING = 40, ENTRY_RUN = 72, ENTRY_SESSION = 104,
    ENTRY_SLOT = 136, ENTRY_BLIND = 140, ENTRY_HASH = 172, ENTRY_MOST = 205
};

static void good_fields(LinkEntry *l)
{
    memset(l, 0, sizeof(*l));
    memcpy(l->key.bytes, good_entry+ENTRY_KEY, sizeof(l->key.bytes));
    memcpy(l->binding.bytes, good_entry+ENTRY_BINDING, sizeof(l->binding.bytes));
    memcpy(l->run.bytes, good_entry+ENTRY_RUN, sizeof(l->run.bytes));
    memcpy(l->session.bytes, good_entry+ENTRY_SESSION, sizeof(l->session.bytes));
    l->slot = 7;
    memcpy(l->blind.bytes, good_entry+ENTRY_BLIND, sizeof(l->blind.bytes));
}

static void entry_bytes_checks(void)
{
    unsigned char got[sizeof(good_entry)+4];
    LinkEntry l;
    good_fields(&l);
    memset(got, 0xa5, sizeof(got));
    link_entry_bytes(&l, got);
    note("S10 the bytes of a link entry", !memcmp(got, good_entry, sizeof(good_entry)));
    note("S10 no byte after the entry", all_same(got+sizeof(good_entry), 4, 0xa5));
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

/* The name is the key of good_entry. */
static const char entry_path[] =
    "links/a0a1a2a3a4a5a6a7a8a9aaabacadaeafb0b1b2b3b4b5b6b7b8b9babbbcbdbebf";

/* A change of good_entry in one byte, in the length or in the mode. */
typedef struct {
    const char *name;
    unsigned at;      /* the byte at this place gets the value TO */
    unsigned char to;
    int again;        /* 1 if H is made again after the change */
    size_t n;         /* the length of the file */
    mode_t mode;
    int good;
} EntryCase;

static const EntryCase entry_case[] = {
    {"F31 a good entry", 0, 'K', 0, 204, 0600, 1},
    {"F31 slot 0", ENTRY_SLOT, 0, 1, 204, 0600, 1},
    {"F31 mode 0644", 0, 'K', 0, 204, 0644, 1},
    {"F31 mode 0400", 0, 'K', 0, 204, 0400, 1},
    {"F32 the first 203 bytes", 0, 'K', 0, 203, 0600, 0},
    {"F32 203 bytes with their H", 0, 'K', 1, 203, 0600, 0},
    {"F32 one more byte", 0, 'K', 0, 205, 0600, 0},
    {"F32 205 bytes with their H", 0, 'K', 1, 205, 0600, 0},
    {"F32 a wrong magic", 7, '2', 1, 204, 0600, 0},
    {"F32 a wrong first byte of H", ENTRY_HASH, 0x23, 0, 204, 0600, 0},
    {"F32 a wrong last byte of H", 203, 1, 0, 204, 0600, 0},
    {"F32 the key of another name", ENTRY_KEY+31, 0xbe, 1, 204, 0600, 0},
    {"F32 another output binding", ENTRY_BINDING+31, 0x5e, 1, 204, 0600, 0},
    {"F32 slot 8", ENTRY_SLOT, 8, 1, 204, 0600, 0},
    {"F32 a slot with its high bit", ENTRY_SLOT+3, 0x80, 1, 204, 0600, 0},
    {"F32 mode 0000", 0, 'K', 0, 204, 0000, 0}
};

static void change_entry(const EntryCase *c, unsigned char *file)
{
    ZkDigest h;
    memset(file, 0, ENTRY_MOST);
    memcpy(file, good_entry, sizeof(good_entry));
    file[c->at] = c->to;
    if (c->again) {
        h = zk_raw_hash(file, (ZkLength){c->n - sizeof(h.bytes)});
        memcpy(file + c->n - sizeof(h.bytes), h.bytes, sizeof(h.bytes));
    }
}

static void note_entry(const char *name, const char *part, int ok)
{
    char text[96];
    snprintf(text, sizeof(text), "%s%s", name, part);
    note(text, ok);
}

/* Before the call each byte of the output is one of the blinder. */
static int read_known(int state, LinkEntry *out)
{
    LinkEntry want;
    good_fields(&want);
    memset(out, 0xc0, sizeof(*out));
    return read_link_entry(state, &want.key, &want.binding, out);
}

/* A refusal has one result, for each cause. */
static void note_missing(const char *name, int state)
{
    LinkEntry got;
    note_entry(name, " counts as missing", !read_known(state, &got));
    note_entry(name, " leaves no byte in the output", all_same(&got, sizeof(got), 0));
}

static int same_entry(const LinkEntry *a, const LinkEntry *b)
{
    return same_digest(&a->key, &b->key) && same_digest(&a->binding, &b->binding) &&
           same_digest(&a->run, &b->run) && same_digest(&a->session, &b->session) &&
           a->slot == b->slot && same_digest(&a->blind, &b->blind);
}

/* The last mode is always 0600, so the next case can write the file. */
static int entry_stays(int state, const unsigned char *file, const EntryCase *c)
{
    int ok = kind_mode(state, entry_path, S_IFREG | c->mode);
    ok &= !fchmodat(state, entry_path, 0600, 0);
    return ok && file_is(state, entry_path, file, c->n) && names_in(state, "links") == 1;
}

static void entry_checks(const char *base)
{
    unsigned char file[ENTRY_MOST];
    LinkEntry got, want;
    BuildTree tree;
    unsigned i;
    int ok;
    new_state(base, &tree);
    NEED(!mkdirat(tree.state, "links", 0700));
    good_fields(&want);
    for (i = 0; i < sizeof(entry_case)/sizeof(*entry_case); ++i) {
        const EntryCase *c = &entry_case[i];
        change_entry(c, file);
        put_bytes(tree.state, entry_path, file, c->n);
        NEED(!fchmodat(tree.state, entry_path, c->mode, 0));
        if (c->good) {
            want.slot = file[ENTRY_SLOT];
            ok = read_known(tree.state, &got);
            note_entry(c->name, " is read", ok == 1 && same_entry(&got, &want));
        } else {
            note_missing(c->name, tree.state);
        }
        note_entry(c->name, " stays as it is", entry_stays(tree.state, file, c));
    }
    tree_close(&tree);
}

/* The path of NAME in the state directory of the last new_state. */
static const char *state_path(const char *name)
{
    static char path[sizeof(workspace) + 112];
    snprintf(path, sizeof(path), "%s/output/.kiln/%s", workspace, name);
    return path;
}

enum { FIFO_LIMIT = 20 };

/* No process opens the other end of a FIFO here, so an open that waits for it has
   no end. The store holds SIGALRM too. So a child ends the test after FIFO_LIMIT
   seconds. */
static pid_t start_limit(const char *name)
{
    pid_t child, test = getpid();
    NEED(!fflush(stdout));
    child = fork();
    NEED(child >= 0);
    if (!child) {
        sleep(FIFO_LIMIT);
        if (getppid() == test) {
            printf("FAIL %s, no end after %d s\n", name, FIFO_LIMIT);
            fflush(stdout);
            kill(test, SIGKILL);
        }
        _exit(1);
    }
    return child;
}

static void stop_limit(pid_t child)
{
    NEED(!kill(child, SIGKILL) && waitpid(child, NULL, 0) == child);
}

/* There is no regular file at the name. The reader makes and removes nothing. */
static void entry_place_checks(const char *base)
{
    static const char target[] = "../good-entry";
    const char *beside = target + 3;
    char capitals[sizeof(entry_path)];
    char to[sizeof(target)];
    struct stat st;
    BuildTree tree;
    pid_t limit;
    new_state(base, &tree);
    note_missing("F33 no links directory", tree.state);
    note("F33 no links directory is made", fstatat(tree.state, "links", &st, AT_SYMLINK_NOFOLLOW) &&
         errno == ENOENT);
    tree_close(&tree);

    new_state(base, &tree);
    NEED(!mkdirat(tree.state, "links", 0700));
    note_missing("F33 an absent name", tree.state);
    note("F33 an absent name stays absent", !names_in(tree.state, "links"));
    memcpy(capitals, entry_path, sizeof(capitals));
    capitals[sizeof("links/") - 1] = 'A';
    put_bytes(tree.state, capitals, good_entry, sizeof(good_entry));
    note_missing("F33 a good entry with a capital in its name", tree.state);
    note("F33 the entry with a capital stays", names_in(tree.state, "links") == 1 &&
         file_is(tree.state, capitals, good_entry, sizeof(good_entry)));
    tree_close(&tree);

    new_state(base, &tree);
    NEED(!mkdirat(tree.state, "links", 0700));
    put_bytes(tree.state, beside, good_entry, sizeof(good_entry));
    NEED(!symlinkat(target, tree.state, entry_path));
    note_missing("F33 a symbolic link to a good entry", tree.state);
    note("F33 the symbolic link and its target stay",
         readlinkat(tree.state, entry_path, to, sizeof(to)) == sizeof(target) - 1 &&
         !memcmp(to, target, sizeof(target) - 1) &&
         file_is(tree.state, beside, good_entry, sizeof(good_entry)));
    tree_close(&tree);

    new_state(base, &tree);
    NEED(!mkdirat(tree.state, "links", 0700));
    NEED(!mkdirat(tree.state, entry_path, 0700));
    note_missing("F33 a directory as the name", tree.state);
    note("F33 the directory stays", kind_mode(tree.state, entry_path, S_IFDIR | 0700));
    tree_close(&tree);

    new_state(base, &tree);
    NEED(!mkdirat(tree.state, "links", 0700));
    NEED(!mkfifo(state_path(entry_path), 0600));
    limit = start_limit("F33 a FIFO as the name");
    note_missing("F33 a FIFO as the name", tree.state);
    stop_limit(limit);
    note("F33 the FIFO stays", kind_mode(tree.state, entry_path, S_IFIFO | 0600));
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
    given_draft = given_work = NULL;
    draft_clear = work_clear = 0;
    sealed_size = 0;
    reply_size = -1;
    synced_size = -1;
    writes = caught_writes = 0;
    entry_calls = prints = syncs = flushes = prover_calls = 0;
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

/* The output of session_end for T goes to a file. The text before it stands for the
   reply of `build`. As in runcli.c, it is out before session_end starts. */
static int end_trip(const Trip *t, ProveMode mode, BuildTree *tree, char *text, size_t cap)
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
    given_work = (const unsigned char *)w;
    prover = mode;
    watch_signals(old, &mask);
    reply_begin(&reply);
    fputs(build_reply, stdout);
    reply_end(&reply);
    masks_lost += !mask_is(&case_mask);
    status = session_end(w, tree, &t->graph, &t->options, &t->run, "Ok");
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

static int try_end(ProveMode mode, BuildTree *tree, char *text, size_t cap)
{
    return end_trip(&cold, mode, tree, text, cap);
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

/* The numbers show the cause of a failed check. */
static void note_links(const char *name, const char *part, int state, int ok)
{
    note_entry(name, part, ok);
    if (!ok)
        printf("  %u writes of a link entry, %d names in links\n", entry_calls,
               names_in(state, "links"));
}

/* F38: with no new pair of files there is no link entry. */
static void no_link_entry(const char *name, int state)
{
    note_links(name, ", F38 no link entry", state, !entry_calls && !names_in(state, "links"));
}

/* The bytes of docs/SESSION.md for slot I of T. The encoder of runproof.c is not
   in use here. The prover got the link blinder K for this slot. */
static void expected_entry(const Trip *t, unsigned i, unsigned k, unsigned char *file)
{
    ZkDigest key, h;
    NEED(air_from_hex(&t->run.step[i].row.key, &key));
    memset(file, 0, sizeof(good_entry));
    memcpy(file, "KILNLNK1", 8);
    memcpy(file+ENTRY_KEY, key.bytes, sizeof(key.bytes));
    memcpy(file+ENTRY_BINDING, t->receipt.binding[i].bytes, sizeof(key.bytes));
    memcpy(file+ENTRY_RUN, session.run.bytes, sizeof(key.bytes));
    memcpy(file+ENTRY_SESSION, sealed_digest.bytes, sizeof(key.bytes));
    file[ENTRY_SLOT] = (unsigned char)i;
    memcpy(file+ENTRY_BLIND, given[4+k].bytes, sizeof(key.bytes));
    h = zk_raw_hash(file, (ZkLength){ENTRY_HASH});
    memcpy(file+ENTRY_HASH, h.bytes, sizeof(h.bytes));
}

static const char *link_path(const Trip *t, unsigned i)
{
    static char path[96];
    snprintf(path, sizeof(path), "links/%s", t->run.step[i].row.key.hex);
    return path;
}

/* Each slot of SLOTS has its entry of the last proof, and links has COUNT names. */
static int entries_are(int state, const Trip *t, unsigned slots, int count)
{
    unsigned char want[sizeof(good_entry)];
    unsigned i, k = 0;
    int ok = sealed_size && names_in(state, "links") == count;
    for (i = 0; i < t->graph.count; ++i) {
        if (t->graph.key[i] != i)
            continue;
        if (slots >> i & 1) {
            expected_entry(t, i, k, want);
            ok &= file_is(state, link_path(t, i), want, sizeof(want));
        }
        ++k;
    }
    return ok;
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
    no_link_entry(name, tree.state);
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
    no_link_entry("F12", tree.state);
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
    no_link_entry("F29 an old proof", tree.state);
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
    note_links(name, ", F39 all link entries", tree.state,
               entries_are(tree.state, &cold, ALL, ACTIONS));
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
    note_links("F40", " SIGTERM comes after the last link entry", tree.state,
               signal_waits(SIGTERM) && caught_writes == 2 + ACTIONS);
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
             (points_seen & ~AT_ENTRY) == (AT_SYNC | AT_PROOF_SYNC | AT_WRITE | AT_PROOF_WRITE),
             got, text);
    for (i = 0; i < sizeof(point)/sizeof(point[0]); ++i)
        note(point[i], (points_seen & ~points_open) >> i & 1);
    note_links("F41", " the mask after the write of a link entry", tree.state,
               (points_seen & ~points_open & AT_ENTRY) != 0);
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

/* A child that a signal ends has the exit -SIGNAL here. */
static int child_end(pid_t child)
{
    int end = 0;
    NEED(waitpid(child, &end, 0) == child);
    return WIFEXITED(end) ? WEXITSTATUS(end) : -WTERMSIG(end);
}

/* A short read or a line too large for TEXT cannot match the expected output. */
static size_t read_stdout(int state, char *text, size_t cap)
{
    int fd = openat(state, "stdout", O_RDONLY | O_CLOEXEC);
    struct stat st;
    ssize_t n;
    NEED(fd >= 0 && !fstat(fd, &st));
    n = pread(fd, text, cap - 1, 0);
    NEED(n >= 0 && !close(fd));
    text[n] = 0;
    return n == st.st_size ? (size_t)n : cap;
}

/* SIGXFSZ has its default action here, which ends the process. So session_end
   runs in a child. */
static void limit_end(const char *base, const char *name, CallMode mode)
{
    char text[512];
    BuildTree tree;
    int got;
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
    got = child_end(child);
    read_stdout(tree.state, text, sizeof(text));
    note_end(name, got == 1 && reason_line(text, "StoreFault", AIR_OK) &&
             !names_in(tree.state, "sessions"), got, text);
    tree_close(&tree);
}

static void limit_checks(const char *base)
{
    limit_end(base, "F25 the statement file is above the file size limit", CALL_STATEMENT_LIMIT);
    limit_end(base, "F25 the proof file is above the file size limit", CALL_PROOF_LIMIT);
}

/* The reader of runproof.c gives the blinder of each tag in the statement. */
static int entries_open_tags(int state)
{
    SvBytes file;
    AirError detail = AIR_OK;
    LinkEntry got;
    ZkDigest key, tag;
    unsigned i;
    int ok;
    file.p = sealed_file;
    file.n = sealed_size;
    memset(&reread, 0, sizeof(reread));
    ok = read_statement(&file, &reread, &detail) == SV_OK && reread.tags.count == ACTIONS;
    for (i = 0; ok && i < ACTIONS; ++i) {
        NEED(air_from_hex(&cold.run.step[i].row.key, &key));
        ok = read_link_entry(state, &key, &cold.receipt.binding[i], &got);
        air_link_tag(&got.blind, &got.binding, &tag);
        ok = ok && same_digest(&tag, &reread.tags.tag[i]);
    }
    return ok;
}

/* A proof of T and its store, with no session line. Only session_end reads the link
   entries and refuses a hit that has none. Here the entry of each hit has only zero
   bytes. */
static NoProof try_trip(const BuildTree *tree, const Trip *t)
{
    AirError fault = AIR_OK;
    NoProof reason;
    Digest id;
    session.cache = t->cache;
    air_hex(session.run, &id);
    clear_calls();
    prover = PROVE_FAKE;
    reason = make_session(&session, tree, &t->graph, &t->run, &t->options, &id, &proven, &fault);
    drop_proof(&proven);
    count_release();
    return reason;
}

/* Slot 1 is the action of slot 0 again, as in S3. */
static void early_graph(BuildGraph *g, const Digest *tool)
{
    BuildIssue issue = {0};
    new_graph(g, tool, 0);
    g->rule[2] = g->rule[1];
    g->rule[1] = g->rule[0];
    memset(&g->rule[3], 0, sizeof(g->rule[3]));
    g->count = g->capacity = 3;
    NEED(build_graph(g, &issue) == BUILD_OK && g->keys == 5 && !g->key[1] && g->key[2] == 2);
}

static void start_entry_checks(const char *base)
{
    char text[512], home[sizeof(workspace)];
    BuildTree tree;
    BuildGraph graph;
    Digest tool;
    int got;
    new_session(1);
    new_state(base, &tree);
    got = try_end(PROVE_FAKE, &tree, text, sizeof(text));
    note_links("F35", " one link entry for each start", tree.state, !got && proof_line(text) &&
               entries_are(tree.state, &cold, ALL, ACTIONS));
    note("F35 the directory is private", kind_mode(tree.state, "links", S_IFDIR | 0700));
    note("F35 the entries open the tags", entries_open_tags(tree.state));
    tree_close(&tree);

    new_home(base, home, &tool);
    early_graph(&graph, &tool);
    run_trip(home, &graph, 0, 0, &early);
    NEED(early.run.executed == 5 && !early.fault);
    NEED(tree_open(&tree, home, TREE_BUILD) == FS_OK);
    note_links("F36", " slot 2 has blinder 1 after a repeated action", tree.state,
               try_trip(&tree, &early) == NP_NONE && entries_are(tree.state, &early, 5, 2));
    tree_close(&tree);
}

/* Slots 1 and 3 of PARTIAL start. Its other slots are hits with the keys of COLD.
   AGAIN has the keys of COLD too, but each slot starts. try_trip loads no entry, so
   the links of these hits are zero. No check here reads them: F44 does that. */
static void hit_entry_checks(const char *base)
{
    unsigned char kept[2][sizeof(good_entry)];
    BuildTree tree;
    int ok;
    new_session(1);
    new_state(base, &tree);
    ok = try_trip(&tree, &cold) == NP_NONE;
    expected_entry(&cold, 0, 0, kept[0]);
    expected_entry(&cold, 2, 2, kept[1]);
    session.run.bytes[0] ^= 0x80;
    ok &= try_trip(&tree, &partial) == NP_NONE;
    note_links("F37", " a hit writes no link entry", tree.state, ok && entry_calls == 2 &&
               file_is(tree.state, link_path(&cold, 0), kept[0], sizeof(kept[0])) &&
               file_is(tree.state, link_path(&cold, 2), kept[1], sizeof(kept[1])));
    note_links("F37", " the starts beside a hit write theirs", tree.state,
               entries_are(tree.state, &partial, 1u << 1 | 1u << 3, ACTIONS+2));
    session.run.bytes[0] ^= 0x40;
    ok = try_trip(&tree, &again) == NP_NONE;
    note_links("F37", " a forced start replaces the old entry", tree.state,
               ok && entries_are(tree.state, &again, ALL, ACTIONS+2));
    tree_close(&tree);
    new_session(1);
}

/* The graph of EARLY with one more action: slot 3 is slot 2 of the diamond. */
static void linked_graph(BuildGraph *g, const Digest *tool)
{
    BuildIssue issue = {0};
    new_graph(g, tool, 0);
    g->rule[3] = g->rule[2];
    g->rule[2] = g->rule[1];
    g->rule[1] = g->rule[0];
    NEED(build_graph(g, &issue) == BUILD_OK && g->keys == 13 && !g->key[1] && g->key[3] == 3);
}

/* Slot 0 starts, because its source has a new comment. Its output is the same, so
   slots 2 and 3 are hits. */
static void run_linked(const char *base)
{
    char home[sizeof(workspace)];
    BuildGraph graph;
    Digest tool;
    unsigned i;
    new_home(base, home, &tool);
    linked_graph(&graph, &tool);
    run_trip(home, &graph, 0, 0, &linked);
    put_home(home, "source/src/seed.c", "A#new", 5);
    run_trip(home, &graph, 0, 0, &linked);
    NEED(linked.run.executed == 1 && linked.run.hits == (1u << 2 | 1u << 3) && !linked.fault);
    for (i = 0; i < LINKS; ++i) {
        LinkEntry *l = &maker[i];
        NEED(air_from_hex(&linked.run.step[hit_slot[i]].row.key, &l->key));
        l->binding = linked.receipt.binding[hit_slot[i]];
        memset(&l->run, 0x21 + (int)i, sizeof(l->run));
        memset(&l->session, 0x31 + (int)i, sizeof(l->session));
        l->slot = maker_slot[i];
        memset(&l->blind, 0xc1 + (int)i, sizeof(l->blind));
    }
}

static void put_entry(int state, unsigned i, const LinkEntry *l)
{
    unsigned char file[sizeof(good_entry)];
    const char *path = link_path(&linked, hit_slot[i]);
    link_entry_bytes(l, file);
    put_bytes(state, path, file, sizeof(file));
    NEED(!fchmodat(state, path, 0600, 0));
}

static int maker_stays(int state, unsigned i)
{
    unsigned char want[sizeof(good_entry)];
    link_entry_bytes(&maker[i], want);
    return file_is(state, link_path(&linked, hit_slot[i]), want, sizeof(want));
}

/* The word L of the sealed statement. The reader of runproof.c is not in use. */
static const unsigned char *links_field(void)
{
    size_t at = PLAN_AT + 4;
    if (sealed_size < at)
        return NULL;
    at += zk_read(sealed_file + PLAN_AT);
    if (at + 8 + 32*LINKED_TAGS > sealed_size || zk_read(sealed_file + at) != LINKED_TAGS)
        return NULL;
    return sealed_file + at + 4 + 32*LINKED_TAGS;
}

/* Each link has the N bytes of WANT at AT. */
static int links_have(size_t at, size_t n, unsigned char want[LINKS][LINK_BYTES])
{
    const unsigned char *p = links_field();
    unsigned i;
    int ok = p && zk_read(p) == LINKS &&
             sealed_size >= (size_t)(p - sealed_file) + 4 + LINKS*LINK_BYTES;
    for (i = 0; ok && i < LINKS; ++i)
        ok = !memcmp(p + 4 + i*LINK_BYTES + at, want[i] + at, n);
    return ok;
}

static int tag_opens(unsigned k, const ZkDigest *blind, const ZkDigest *binding)
{
    const unsigned char *p = links_field();
    ZkDigest tag;
    air_link_tag(blind, binding, &tag);
    return p && !memcmp(p - 32*(LINKED_TAGS - k), tag.bytes, sizeof(tag.bytes));
}

static int hit_blinders(void)
{
    return prover_calls == 1 && given_count == 4 + LINKED_TAGS &&
           same_digest(&given[5], &maker[0].blind) && same_digest(&given[6], &maker[1].blind);
}

static void link_field_checks(void)
{
    unsigned char want[LINKS][LINK_BYTES];
    const unsigned char *p = links_field();
    unsigned i;
    memset(want, 0, sizeof(want));
    for (i = 0; i < LINKS; ++i) {
        want[i][0] = (unsigned char)hit_slot[i];
        memcpy(want[i] + 4, maker[i].run.bytes, 32);
        memcpy(want[i] + 36, maker[i].session.bytes, 32);
        want[i][68] = (unsigned char)maker_slot[i];
    }
    note("F44 L is the number of hits", p && zk_read(p) == LINKS);
    if (!p || zk_read(p) != LINKS)
        printf("  %s, L is %u\n", p ? "a statement" : "no statement", p ? zk_read(p) : 0);
    note("F44 the links are in the order of the slots of this run", links_have(0, 4, want));
    note("F44 the run of each maker", links_have(4, 32, want));
    note("F44 the session digest of each maker", links_have(36, 32, want));
    note("F44 the slot in each maker", links_have(68, 4, want));
    note("F44 the main root is after the links", p && zk_read(p) == LINKS &&
         sealed_size == (size_t)(p - sealed_file) + 4 + LINKS*LINK_BYTES + ROOT_FIELD &&
         all_same(sealed_file + sealed_size - ROOT_FIELD, ROOT_FIELD, 0x5a));
    note("F44 the tag of the start", tag_opens(0, &given[4], &linked.receipt.binding[0]));
    note("F44 the tag of slot 2 has l and B of its entry",
         tag_opens(1, &maker[0].blind, &maker[0].binding));
    note("F44 the tag of slot 3 has l and B of its entry",
         tag_opens(2, &maker[1].blind, &maker[1].binding));
}

/* One hit has no good entry. The entry of the other hit is good, so its blinder is in
   the work until the end. */
static void no_link(const char *base, const char *name, unsigned bad, int wrong)
{
    char text[512];
    LinkEntry l = maker[bad];
    BuildTree tree;
    int got;
    new_state(base, &tree);
    NEED(!mkdirat(tree.state, "links", 0700));
    put_entry(tree.state, !bad, &maker[!bad]);
    l.binding.bytes[0] ^= 1;
    if (wrong)
        put_entry(tree.state, bad, &l);
    got = end_trip(&linked, PROVE_FAKE, &tree, text, sizeof(text));
    note_end(name, got == 1 && reason_line(text, "LinkMissing", AIR_OK), got, text);
    note_entry(name, ", no call of the prover", !prover_calls);
    note_entry(name, ", the work is clear when it is freed", work_clear);
    note_entry(name, ", nothing is left", !names_in(tree.state, "sessions") && !entry_calls &&
               names_in(tree.state, "links") == 1 + wrong && maker_stays(tree.state, !bad));
    tree_close(&tree);
}

static void link_checks(const char *base)
{
    char text[512];
    BuildTree tree;
    ZkDigest first;
    int got;
    run_linked(base);
    new_session(1);
    session.cache = linked.cache;
    new_state(base, &tree);
    NEED(!mkdirat(tree.state, "links", 0700));
    put_entry(tree.state, 0, &maker[0]);
    put_entry(tree.state, 1, &maker[1]);
    got = end_trip(&linked, PROVE_FAKE, &tree, text, sizeof(text));
    note_end("F44 a proof of one start and two hits", !got && proof_line(text) &&
             pair_there(tree.state), got, text);
    link_field_checks();
    note("F44 a hit gives the blinder of its entry to the prover", hit_blinders());
    note("F44 the start has a new blinder", prover_calls == 1 &&
         given_count == 4 + LINKED_TAGS && all_fresh(given, 4 + LINKED_TAGS));
    note("F44 no link blinder is in the statement", sealed_size &&
         !holds(sealed_file, sealed_size, &given[4]) &&
         !holds(sealed_file, sealed_size, &maker[0].blind) &&
         !holds(sealed_file, sealed_size, &maker[1].blind));
    note("F44 the secrets are clear when they are freed", draft_clear && work_clear);
    note_links("F44", " the start writes its entry, and those of the hits stay", tree.state,
               entries_are(tree.state, &linked, 1, 3) && maker_stays(tree.state, 0) &&
               maker_stays(tree.state, 1));
    first = given[4];
    session.run.bytes[0] ^= 0x80;
    NEED(!unlinkat(tree.state, "stdout", 0));
    got = end_trip(&linked, PROVE_FAKE, &tree, text, sizeof(text));
    note_end("F44 in a second proof only the start has a new blinder", !got && hit_blinders() &&
             !same_digest(&first, &given[4]), got, text);
    tree_close(&tree);
    no_link(base, "F45 the second hit has no entry", 1, 0);
    no_link(base, "F45 the first hit has an entry with a wrong B", 0, 1);
    new_session(1);
}

/* A fault in a link entry does not change the result. The next entry follows. */
static void entry_fault(const char *name, BuildTree *tree)
{
    char text[512];
    int got = try_end(PROVE_FAKE, tree, text, sizeof(text));
    note_end(name, !got && proof_line(text) && pair_there(tree->state), got, text);
    note_links(name, ", a write for each start", tree->state, entry_calls == ACTIONS);
}

static void entry_fault_checks(const char *base)
{
    static const char target[] = "../old-entry";
    char to[sizeof(target)];
    BuildTree tree;
    pid_t limit;
    new_state(base, &tree);
    NEED(!mkdirat(tree.state, "links", 0500));
    entry_fault("F42 links with mode 0500", &tree);
    note("F42 links with mode 0500 stays empty", !names_in(tree.state, "links"));
    NEED(!fchmodat(tree.state, "links", 0700, 0));
    tree_close(&tree);

    new_state(base, &tree);
    NEED(!mkdirat(tree.state, "elsewhere", 0700));
    NEED(!symlinkat("elsewhere", tree.state, "links"));
    entry_fault("F42 links as a symbolic link", &tree);
    note("F42 no entry goes through that link", !names_in(tree.state, "elsewhere"));
    tree_close(&tree);

    new_state(base, &tree);
    NEED(!mkdirat(tree.state, "links", 0700));
    put_bytes(tree.state, target + 3, "old", 3);
    NEED(!symlinkat(target, tree.state, link_path(&cold, 0)));
    entry_fault("F42 a symbolic link at links/KEY", &tree);
    note("F42 that symbolic link and its target stay",
         readlinkat(tree.state, link_path(&cold, 0), to, sizeof(to)) == sizeof(target) - 1 &&
         !memcmp(to, target, sizeof(target) - 1) && file_is(tree.state, target + 3, "old", 3));
    note_links("F42", " the entries after that symbolic link", tree.state,
               entries_are(tree.state, &cold, ALL & ~1, ACTIONS));
    tree_close(&tree);

    new_state(base, &tree);
    NEED(!mkdirat(tree.state, "links", 0700));
    NEED(!mkdirat(tree.state, link_path(&cold, 0), 0700));
    entry_fault("F42 a directory at links/KEY", &tree);
    note("F42 that directory stays", kind_mode(tree.state, link_path(&cold, 0), S_IFDIR | 0700));
    note_links("F42", " the entries after that directory", tree.state,
               entries_are(tree.state, &cold, ALL & ~1, ACTIONS));
    tree_close(&tree);

    new_state(base, &tree);
    NEED(!mkdirat(tree.state, "links", 0700));
    NEED(!mkfifo(state_path(link_path(&cold, 0)), 0600));
    limit = start_limit("F42 a FIFO at links/KEY");
    entry_fault("F42 a FIFO at links/KEY", &tree);
    stop_limit(limit);
    note("F42 that FIFO stays", kind_mode(tree.state, link_path(&cold, 0), S_IFIFO | 0600));
    note_links("F42", " the entries after that FIFO", tree.state,
               entries_are(tree.state, &cold, ALL & ~1, ACTIONS));
    tree_close(&tree);

    new_state(base, &tree);
    call_mode = CALL_ENTRY_LIMIT;
    entry_fault("F42 the first entry is above the file size limit", &tree);
    note_links("F42", " the entries after that limit", tree.state, !caught &&
               entries_are(tree.state, &cold, ALL & ~1, ACTIONS-1));
    tree_close(&tree);
}

/* The proof file is in its place, so an interrupt does not stop the link entries. */
static void renamed_checks(const char *base)
{
    char text[512];
    BuildTree tree;
    int got;
    new_state(base, &tree);
    call_mode = CALL_RENAMED_INT;
    got = try_end(PROVE_FAKE, &tree, text, sizeof(text));
    note_end("F39 an interrupt after the rename of the proof file", !got && proof_line(text) &&
             pair_there(tree.state) && signal_waits(SIGINT), got, text);
    note_links("F39", " that interrupt stops no link entry", tree.state,
               caught_writes == 2 + ACTIONS && entries_are(tree.state, &cold, ALL, ACTIONS));
    tree_close(&tree);
}

/* These look at all calls of end_trip and try_trip in this process, thus not at
   F25. A proof buffer is in F8, F10 to F16, F18, F20, F21, F26, F28, F35, F36, in
   F39 with SIGINT, twice each in F22, F24, F29 and F44, three times in F37 and six
   times in F42. A statement buffer is in the same cases, in F9 and in the other
   case of F18.
   The prover runs for minutes, so it must not hold a signal. */
static void total_checks(void)
{
    note("F20 each case keeps the mask of the process", !masks_lost);
    note("F20 the prover has the mask of the process", !prover_masks);
    note("F23 each proof buffer is released one time", buffers >= 33 && !misreleased);
    note("F24 each case holds the signals in the store", !stores_open);
    note("F24 each case keeps the action of SIGXFSZ", !sizes_lost);
    note("F27 each statement buffer is released one time", statements >= 35 &&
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
        e = check_pair(&proof, &other, NULL, NULL, &detail);
    note_code(part, " with the old digest", e, SV_STATEMENT);
    name_digest(&other.digest.digest, &proof);
    note_code(part, " with the new digest", check_pair(&proof, &other, NULL, NULL, &detail), SV_PROOF);
}

static unsigned blinders_in(const SessionProof *made)
{
    unsigned i, found = 0;
    for (i = 4; i < given_count; ++i)
        found += holds((const unsigned char *)made, sizeof(*made), &given[i]);
    return found;
}

static void no_blinder(const char *name, ProveMode mode, AirError want)
{
    AirError e = try_proof(mode, 0);
    note(name, e == want && given_count == SECRETS && !blinders_in(&proven));
}

/* The link entries need the link blinders after the draft is clear. Their copy is
   in the bytes of SessionProof. */
static void copy_checks(void)
{
    unsigned before, after;
    AirError e;
    new_session(1);
    e = try_proof(PROVE_FAKE, 0);
    before = blinders_in(&proven);
    drop_proof(&proven);
    after = blinders_in(&proven);
    note("F43 drop_proof clears the copy of the link blinders", !e && before == ACTIONS && !after);
    if (before != ACTIONS || after)
        printf("  %u link blinders before drop_proof, %u after it\n", before, after);
    no_blinder("F43 no copy after a fault of the prover", PROVE_FAULT, AIR_QUOTIENT);
    no_blinder("F43 no copy after a refusal of the verifier", PROVE_REFUSED, AIR_FORMAT);
}

/* The buffer has the full record before each call. So only the length shows that
   the last byte of the file is absent. */
static void record_checks(const char *base)
{
    unsigned char file[SV_RECORD_BYTES];
    BuildTree tree;
    SvRecord got;
    ZkDigest run, h;
    Digest name;
    memset(run.bytes, 0x11, sizeof(run.bytes));
    air_hex(run, &name);
    memset(file, 0, sizeof(file));
    memcpy(file, "KILNUSE1", 8);
    memcpy(file + 8, run.bytes, sizeof(run.bytes));
    h = zk_raw_hash(file, (ZkLength){sizeof(file) - sizeof(h.bytes)});
    memcpy(file + sizeof(file) - sizeof(h.bytes), h.bytes, sizeof(h.bytes));
    new_state(base, &tree);
    old_bytes = file;
    put_bytes(tree.state, name.hex, file, sizeof(file));
    note_code("V1", " a full record is read", read_record(tree.state, &run, &got), SV_OK);
    put_bytes(tree.state, name.hex, file, sizeof(file) - 1);
    note_code("V1", " a record without its last byte", read_record(tree.state, &run, &got), SV_RECORD);
    old_bytes = NULL;
    tree_close(&tree);
}

/* As closed_entry of refuse.c. Each mode is open to root, and then the row of NAME fails
   for a cause that is not in `verify`. */
static void note_closed(const char *name, int root, const char *path, int way)
{
    char text[96];
    int closed = faccessat(root, path, way, AT_EACCESS) && errno == EACCES;
    snprintf(text, sizeof(text), "%s is %s", name,
             closed ? "closed to this user" : "open, do not run as root");
    note(text, closed);
}

/* The caller of check_links closes DIR. */
static SvCode links_code(const SvStatement *s, const char *record)
{
    int dir = -1;
    SvCode e = check_links(s, record, &dir);
    NEED(dir < 0 || !close(dir));
    return e;
}

/* A DIR that does not open is a fault of step 5, also with no link. */
static void record_dir_checks(const char *base)
{
    static SvStatement plain;
    BuildTree tree;
    const char *dir;
    plain.plan.graph = cold.graph;
    new_state(base, &tree);
    dir = state_path("records");
    note_code("V2", " no link and an absent DIR", links_code(&plain, dir), SV_RECORD);
    put_bytes(tree.state, "records", "", 0);
    note_code("V2", " no link and a file as DIR", links_code(&plain, dir), SV_RECORD);
    NEED(!unlinkat(tree.state, "records", 0) && !mkdirat(tree.state, "records", 0));
    note_closed("V2 a DIR with mode 0000", tree.state, "records", R_OK);
    note_code("V2", " no link and a DIR with mode 0000", links_code(&plain, dir), SV_RECORD);
    NEED(!fchmodat(tree.state, "records", 0700, 0));
    note_code("V2", " no link and a DIR that opens", links_code(&plain, dir), SV_OK);
    tree_close(&tree);
}

enum { A_SIZE = 662, B_SIZE = 806, D_SIZE = 1184, RULE_BYTES = 137, PROOF_HEAD = 48 };
/* The offsets in a record. */
enum { USE_RUN = 8, USE_SESSION = 40, USE_DECISIONS = 72, USE_TAGS = 104 };

/* A statement, the record that it must get, and the records of its makers. */
typedef struct {
    unsigned char statement[D_SIZE], record[SV_RECORD_BYTES], maker[2][SV_RECORD_BYTES];
    size_t n;
    unsigned makers, links;
} VerifySample;

static VerifySample sample_a, sample_b, sample_d;
static const VerifySample *verify_sample; /* the one of the row */
static int records_dir = -1;              /* DIR */
static int names_before;                  /* the names in DIR before the call */
static unsigned char rival_bytes[SV_RECORD_BYTES];

static void read_base(const char *path, unsigned char *out, size_t n)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    NEED(fd >= 0 && read(fd, out, n) == (ssize_t)n && !close(fd));
}

static unsigned char *add_same(unsigned char *p, unsigned char value, size_t n)
{
    memset(p, value, n);
    return p + n;
}

static void hex_at(const unsigned char *p, Digest *out)
{
    ZkDigest d;
    memcpy(d.bytes, p, sizeof(d.bytes));
    air_hex(d, out);
}

static void seal_record(unsigned char *record)
{
    ZkDigest h = zk_raw_hash(record, (ZkLength){SV_RECORD_BYTES - 32});
    memcpy(record + SV_RECORD_BYTES - 32, h.bytes, sizeof(h.bytes));
}

static void start_record(unsigned char *record, unsigned char run, const ZkDigest *session)
{
    memset(record, 0, SV_RECORD_BYTES);
    memcpy(record, "KILNUSE1", 8);
    memset(record + USE_RUN, run, 32);
    memcpy(record + USE_SESSION, session->bytes, 32);
}

/* Statement D, made from B as in base_d of refuse.c. Its rules are P, P again, Q and
   R. The representatives are the slots 0, 2 and 3, all with a hit. So the number of a
   tag is not its slot. */
static void make_statement_d(const unsigned char *b, const ZkDigest *of_a, unsigned char *out)
{
    static const unsigned decision[8] = {1, 0, 1, 1, 0, 0, 0, 0};
    static const unsigned link[3][2] = {{0, 0x11}, {2, 0x11}, {3, 0x44}};
    unsigned char *p = add_bytes(out, b, 12);
    unsigned i;
    p = add_same(p, 0x55, 32);
    p = add_word(p, 784);
    p = add_bytes(p, b + 48, 16);
    p = add_word(p, 4);
    p = add_bytes(p, b + 68, 4);
    p = add_word(p, 4);
    p = add_bytes(p, b + 76, 4);
    p = add_bytes(p, b + 80, RULE_BYTES);
    p = add_bytes(p, b + 80, RULE_BYTES);
    p = add_bytes(p, b + 217, RULE_BYTES);
    p = add_bytes(p, b + 217, RULE_BYTES);
    p[106 - RULE_BYTES] = p[121 - RULE_BYTES] = p[136 - RULE_BYTES] = 'c';
    p = add_bytes(p, b + 354, 12);
    for (i = 0; i < 8; ++i) {
        p = add_word(p, decision[i]);
        p = add_word(p, 0);
    }
    p = add_bytes(p, b + 430, 128);
    p = add_word(p, 3);
    p = add_bytes(p, b + 562, 64);
    p = add_same(p, 0x33, 32);
    p = add_word(p, 3);
    for (i = 0; i < 3; ++i) {
        p = add_word(p, link[i][0]);
        p = add_same(p, (unsigned char)link[i][1], 32);
        p = add_bytes(p, of_a->bytes, 32);
        p = add_word(p, link[i][0]);
    }
    p = add_bytes(p, b + 774, 32);
    NEED(p - out == D_SIZE);
}

/* The first maker of D is the record of A with its slot 1 moved to slot 2. The second
   one has only slot 3. The record of D is by hand, from the table of the contract. */
static void make_records_d(const unsigned char *a, const ZkDigest *of_a, const ZkDigest *of_d)
{
    unsigned char *one = sample_d.maker[0], *two = sample_d.maker[1], *own = sample_d.record;
    memcpy(one, a, SV_RECORD_BYTES);
    one[USE_DECISIONS + 4] = 0;
    one[USE_DECISIONS + 8] = 2;
    memcpy(one + USE_TAGS + 64, a + USE_TAGS + 32, 32);
    memset(one + USE_TAGS + 32, 0, 32);
    seal_record(one);

    start_record(two, 0x44, of_a);
    two[USE_DECISIONS + 12] = 2;
    memset(two + USE_TAGS + 96, 0x33, 32);
    seal_record(two);

    start_record(own, 0x55, of_d);
    own[USE_DECISIONS] = own[USE_DECISIONS + 8] = own[USE_DECISIONS + 12] = 1;
    memcpy(own + USE_TAGS, a + USE_TAGS, 32);
    memcpy(own + USE_TAGS + 64, a + USE_TAGS + 32, 32);
    memset(own + USE_TAGS + 96, 0x33, 32);
    seal_record(own);
}

static void make_samples(void)
{
    ZkDigest of_a, of_d;
    read_base("test/s12/A.bin", sample_a.statement, A_SIZE);
    read_base("test/s12/A.record.bin", sample_a.record, SV_RECORD_BYTES);
    read_base("test/s12/B.bin", sample_b.statement, B_SIZE);
    read_base("test/s12/B.record.bin", sample_b.record, SV_RECORD_BYTES);
    memcpy(sample_b.maker[0], sample_a.record, SV_RECORD_BYTES);
    of_a = zk_raw_hash(sample_a.statement, (ZkLength){A_SIZE});
    NEED(!memcmp(sample_a.record + USE_SESSION, of_a.bytes, 32));
    make_statement_d(sample_b.statement, &of_a, sample_d.statement);
    of_d = zk_raw_hash(sample_d.statement, (ZkLength){D_SIZE});
    make_records_d(sample_a.record, &of_a, &of_d);
    sample_a.n = A_SIZE;
    sample_b.n = B_SIZE;
    sample_d.n = D_SIZE;
    sample_b.makers = 1;
    sample_d.makers = 2;
    sample_b.links = 2;
    sample_d.links = 3;
}

/* The mode is that of a record from `verify`, also with a different umask. */
static void put_record(const char *name, const unsigned char *record)
{
    put_bytes(records_dir, name, record, SV_RECORD_BYTES);
    NEED(!fchmodat(records_dir, name, 0600, 0));
}

static void put_rival(void)
{
    Digest name;
    hex_at(verify_sample->record + USE_RUN, &name);
    if (verify_run->rival == RIVAL_DIR) {
        NEED(!mkdirat(records_dir, name.hex, 0700));
        return;
    }
    memcpy(rival_bytes, verify_sample->record, SV_RECORD_BYTES);
    rival_bytes[USE_SESSION] ^= 1;
    if (verify_run->rival == RIVAL_RECORD)
        seal_record(rival_bytes);
    put_record(name.hex, rival_bytes);
}

/* This is step 7. No name is new in DIR before it. The rival comes here, so it is
   between steps 6 and 8. */
static AirError verify_proof(const AirSessionDigest *digest, const unsigned char *data, size_t n)
{
    ZkDigest want = zk_raw_hash(verify_sample->statement, (ZkLength){verify_sample->n});
    see_call(ON_PROOF);
    strays += names_in(records_dir, ".") != names_before;
    if (verify_run->rival) {
        put_rival();
        ++struck;
    }
    strike(ON_PROOF);
    if (verify_run->limited)
        limit_files(&full_size);
    if (verify_run->refused)
        return AIR_FORMAT;
    return n == sizeof(fake_proof) && !memcmp(data, fake_proof, n) &&
           same_digest(&digest->digest, &want) ? AIR_OK : AIR_FINAL;
}

/* How a run of `verify` ends. V_NONE is no run. */
typedef enum {
    V_NONE, V_FIRST, V_UNCHECKED, V_REPLAY, V_RECORD, V_PROOF, V_INT, V_TERM
} VerifyEnd;

/* What has the name of the run in DIR after the call. */
typedef enum { AFTER_ABSENT, AFTER_OWN, AFTER_RIVAL } RecordAfter;

/* NEXT is the name of a second run in the same DIR with no event. */
typedef struct {
    const char *name;
    const VerifySample *sample;
    VerifyEvent event;
    VerifyEnd end;
    RecordAfter after;
    const char *next;
    VerifyEnd next_end;
    int child;
    int plain;       /* no --record */
    mode_t mask;     /* 0 is 022 */
    mode_t dir_mode; /* 0 is 0700 */
} VerifyRow;

static const VerifyRow verify_row[] = {
    {"V3 A gets its record", &sample_a, {0}, V_FIRST, AFTER_OWN,
     "V3 c the same run again", V_REPLAY},
    {"V3 b B gets its record", &sample_b, {0}, V_FIRST, AFTER_OWN},
    {"V3 d the umask 0777", &sample_a, {0}, V_FIRST, AFTER_OWN, NULL, V_NONE, 0, 0, 0777},
    {"V3 e the tags of D are by slot", &sample_d, {0}, V_FIRST, AFTER_OWN},
    {"V4 a refused proof", &sample_a, {0, 0, 0, RIVAL_NONE, 1}, V_PROOF, AFTER_ABSENT,
     "V4 a good proof after it", V_FIRST},
    {"V4 b no --record", &sample_a, {0}, V_UNCHECKED, AFTER_ABSENT, NULL, V_NONE, 0, 1},
    {"V5 a rival record", &sample_a, {0, 0, 0, RIVAL_RECORD}, V_REPLAY, AFTER_RIVAL},
    {"V5 b a rival directory", &sample_a, {0, 0, 0, RIVAL_DIR}, V_REPLAY, AFTER_RIVAL},
    {"V5 b a rival damaged file", &sample_a, {0, 0, 0, RIVAL_DAMAGED}, V_REPLAY, AFTER_RIVAL},
    {"V6 a DIR with mode 0500", &sample_a, {0}, V_RECORD, AFTER_ABSENT,
     NULL, V_NONE, 0, 0, 0, 0500},
    {"V6 b the file size limit", &sample_a, {0, 0, 0, RIVAL_NONE, 0, 1}, V_RECORD, AFTER_ABSENT,
     NULL, V_NONE, 1},
    {"V6 c a fault in the flush of the record", &sample_a, {0, 0, ON_SYNC}, V_RECORD, AFTER_ABSENT},
    {"V6 d a fault in linkat", &sample_a, {0, 0, ON_LINK}, V_RECORD, AFTER_ABSENT},
    {"V6 e a fault in unlinkat", &sample_a, {0, 0, ON_UNLINK}, V_RECORD, AFTER_OWN,
     "V6 e the same run again", V_REPLAY},
    {"V6 f a rival and a fault in unlinkat", &sample_a, {0, 0, ON_UNLINK, RIVAL_RECORD},
     V_RECORD, AFTER_RIVAL},
    {"V6 g a fault in the flush of DIR", &sample_a, {0, 0, ON_DIR_SYNC}, V_RECORD, AFTER_OWN},
    {"V7 a SIGINT in step 7", &sample_a, {ON_PROOF, SIGINT}, V_INT, AFTER_ABSENT,
     "V7 a the same run again", V_FIRST, 1},
    {"V7 b SIGINT in the flush of the record", &sample_a, {ON_SYNC, SIGINT}, V_INT, AFTER_ABSENT,
     "V7 b the same run again", V_FIRST, 1},
    {"V7 c SIGINT after the link", &sample_a, {ON_LINK, SIGINT}, V_INT, AFTER_OWN,
     "V7 c the same run again", V_REPLAY, 1},
    {"V7 d SIGINT in the flush of DIR", &sample_a, {ON_DIR_SYNC, SIGINT}, V_INT, AFTER_OWN,
     "V7 d the same run again", V_REPLAY, 1},
    {"V7 e SIGINT in the flush of stdout", &sample_a, {ON_FLUSH, SIGINT}, V_FIRST, AFTER_OWN,
     NULL, V_NONE, 1},
    {"V7 f SIGINT and a refused proof", &sample_a, {ON_PROOF, SIGINT, 0, RIVAL_NONE, 1}, V_INT,
     AFTER_ABSENT, NULL, V_NONE, 1},
    {"V7 g SIGINT with no --record", &sample_a, {ON_PROOF, SIGINT}, V_INT, AFTER_ABSENT,
     NULL, V_NONE, 1, 1},
    {"V7 h SIGTERM in the flush of the record", &sample_a, {ON_SYNC, SIGTERM}, V_TERM, AFTER_OWN,
     "V7 h the same run again", V_REPLAY, 1},
    {"V7 i SIGINT at the start of reply_begin", &sample_a, {ON_MASK, SIGINT}, V_INT, AFTER_OWN,
     "V7 i the same run again", V_REPLAY, 1}
};

/* The exit and the full output. A child that a signal ends has the exit -SIGNAL. */
static int wanted_end(const VerifySample *s, VerifyEnd end, char *text, size_t cap)
{
    const char *quote = end == V_PROOF ? "\"" : "";
    Digest run, session;
    text[0] = 0;
    if (end == V_INT || end == V_TERM)
        return end == V_INT ? 130 : -SIGTERM;
    if (end == V_FIRST || end == V_UNCHECKED) {
        hex_at(s->record + USE_RUN, &run);
        hex_at(s->record + USE_SESSION, &session);
        snprintf(text, cap, "{\"schema\":\"kiln-verify-v1\",\"result\":\"Accepted\",\"run\":\"%s\","
                 "\"session\":\"%s\",\"record\":\"%s\",\"links\":%u}\n", run.hex, session.hex,
                 end == V_FIRST ? "FirstUse" : "Unchecked", s->links);
        return 0;
    }
    snprintf(text, cap, "{\"schema\":\"kiln-verify-v1\",\"result\":\"Refused\",\"code\":\"%s\","
             "\"detail\":%s%s%s}\n", end == V_REPLAY ? "SESSION_REPLAY" :
             end == V_RECORD ? "SESSION_RECORD" : "SESSION_PROOF", quote,
             end == V_PROOF ? air_error(AIR_FORMAT) : "null", quote);
    return 1;
}

/* The two files of S. */
static void put_run(const BuildTree *tree, const VerifySample *s)
{
    unsigned char file[PROOF_HEAD + sizeof(fake_proof)];
    unsigned char *p = add_bytes(file, "KILNPRF1", 8);
    p = add_word(p, 1);
    p = add_bytes(p, s->record + USE_SESSION, 32);
    p = add_word(p, sizeof(fake_proof));
    add_bytes(p, fake_proof, sizeof(fake_proof));
    put_bytes(tree->state, "proof", file, sizeof(file));
    put_bytes(tree->state, "statement", s->statement, s->n);
    verify_sample = s;
}

/* A new home with the two files of S, and DIR with the records of its makers. */
static void start_verify(const char *base, const VerifySample *s, BuildTree *tree)
{
    Digest name;
    unsigned i;
    new_state(base, tree);
    put_run(tree, s);
    NEED(!mkdirat(tree->state, "records", 0700));
    records_dir = openat(tree->state, "records", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    NEED(records_dir >= 0 && !fstat(records_dir, &record_dir));
    for (i = 0; i < s->makers; ++i) {
        hex_at(s->maker[i] + USE_RUN, &name);
        put_record(name.hex, s->maker[i]);
    }
    temporary[0] = stayed[0] = 0;
}

static void end_verify(BuildTree *tree)
{
    NEED(!close(records_dir));
    records_dir = -1;
    tree_close(tree);
}

/* Both counts include the descriptor used to read the directory. A leak can
   have a higher number than a descriptor that the verifier closed. */
static int open_descriptors(void)
{
    int n = names_in(AT_FDCWD, "/dev/fd");
    NEED(n > 0);
    return n;
}

/* The output goes into the file `stdout` of the state directory. */
static int call_verify(const BuildTree *tree, const VerifyRow *row, const VerifyEvent *event)
{
    char proof[sizeof(workspace) + 112], statement[sizeof(workspace) + 112];
    mode_t mask;
    int status, out, fd;
    strcpy(proof, state_path("proof"));
    strcpy(statement, state_path("statement"));
    memset(calls_seen, 0, sizeof(calls_seen));
    struck = strays = 0;
    syncs = prints = flushes = 0;
    points_seen = points_open = 0;
    names_before = names_in(records_dir, ".");
    NEED(!fflush(stdout));
    out = dup(STDOUT_FILENO);
    fd = openat(tree->state, "stdout", O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    NEED(out >= 0 && fd >= 0 && dup2(fd, STDOUT_FILENO) == STDOUT_FILENO && !close(fd));
    verify_run = event;
    mask = umask(row->mask ? row->mask : 022);
    fd = open_descriptors();
    status = air_verify_files(proof, statement, row->plain ? NULL : state_path("records"));
    files_left = open_descriptors() - fd;
    umask(mask);
    verify_run = NULL;
    NEED(!fflush(stdout) && dup2(out, STDOUT_FILENO) == STDOUT_FILENO && !close(out));
    return status;
}

/* SIGINT stays blocked after the reply, until the process ends. This process goes on,
   so it gives the old mask back. */
static int verify_here(const BuildTree *tree, const VerifyRow *row, const VerifyEvent *event)
{
    sigset_t old;
    int status;
    NEED(!sigprocmask(SIG_BLOCK, NULL, &old));
    status = call_verify(tree, row, event);
    NEED(!sigprocmask(SIG_SETMASK, &old, NULL));
    return status;
}

/* Step 7 ran PROOFS times, each event did happen, no call was for a wrong file, and each
   descriptor is closed. */
static int marks_hold(const VerifyEvent *event, unsigned proofs)
{
    unsigned events = !!event->sig + !!event->fault_at + !!event->rival + !!event->limited;
    unsigned i, ran = 0;
    for (i = 0; calls_seen[i]; ++i)
        ran += calls_seen[i] == ON_PROOF;
    if (ran != proofs)
        printf("  marks: step 7 ran %u times, not %u\n", ran, proofs);
    if (struck != events)
        printf("  marks: %u events, not %u\n", struck, events);
    if (strays)
        printf("  marks: %u calls with a wrong file, digest or DIR\n", strays);
    if (files_left)
        printf("  marks: the open descriptor count changed by %d\n", files_left);
    return ran == proofs && struck == events && !strays && !files_left;
}

/* The signals have their default actions here. So one that is not held ends only the
   child. The mask stays, because a signal that waits must not end the child before
   _exit. The exit 99 is a wrong mark. */
static int verify_child(const BuildTree *tree, const VerifyRow *row)
{
    pid_t child;
    int status;
    NEED(!fflush(stdout));
    child = fork();
    NEED(child >= 0);
    if (!child) {
        NEED(signal(SIGINT, SIG_DFL) != SIG_ERR && signal(SIGTERM, SIG_DFL) != SIG_ERR &&
             signal(SIGXFSZ, SIG_DFL) != SIG_ERR);
        status = call_verify(tree, row, &row->event);
        status = marks_hold(&row->event, 1) ? status : 99;
        fflush(stdout);
        _exit(status);
    }
    return child_end(child);
}

/* DIR has the makers, the name of the run as AFTER says, and the temporary file only
   after a fault in unlinkat. A temporary file that STAYED has no change. */
static int dir_is(const VerifyRow *row, RecordAfter after)
{
    const VerifySample *s = row->sample;
    int left = row->event.fault_at == ON_UNLINK, found = names_in(records_dir, ".");
    int want = (int)s->makers + (after != AFTER_ABSENT) + left + !!stayed[0];
    int ok = found == want &&
             (!left || file_is(records_dir, temporary, s->record, SV_RECORD_BYTES)) &&
             (!stayed[0] || file_is(records_dir, stayed, sample_a.record, SV_RECORD_BYTES));
    Digest name;
    unsigned i;
    for (i = 0; i < s->makers; ++i) {
        hex_at(s->maker[i] + USE_RUN, &name);
        ok = ok && file_is(records_dir, name.hex, s->maker[i], SV_RECORD_BYTES);
    }
    hex_at(s->record + USE_RUN, &name);
    if (after == AFTER_OWN)
        ok = ok && file_is(records_dir, name.hex, s->record, SV_RECORD_BYTES);
    if (after == AFTER_RIVAL)
        ok = ok && (row->event.rival == RIVAL_DIR ?
                    kind_mode(records_dir, name.hex, S_IFDIR | 0700) :
                    file_is(records_dir, name.hex, rival_bytes, SV_RECORD_BYTES));
    if (!ok)
        printf("  DIR: %d names, not %d, or a wrong file\n", found, want);
    return ok;
}

static int verify_output(int state, char *text, size_t cap, const char *want)
{
    size_t n = read_stdout(state, text, cap);
    return n < cap && n == strlen(want) && !memcmp(text, want, n);
}

/* Exercise the checks with a higher descriptor still open and with extra bytes. */
static void verify_controls(const char *base)
{
    BuildTree tree;
    char text[16];
    int before = open_descriptors();
    int low = dup(STDOUT_FILENO), high = dup(STDOUT_FILENO);
    NEED(low >= 0 && high > low && !close(low));
    note("V8 a higher descriptor left open", open_descriptors() == before + 1);
    NEED(!close(high));
    new_state(base, &tree);
    put_bytes(tree.state, "stdout", "", 1);
    note("V8 a zero byte is not silence", !verify_output(tree.state, text, sizeof(text), ""));
    put_bytes(tree.state, "stdout", "ok\n\0x", 5);
    note("V8 bytes after a reply", !verify_output(tree.state, text, sizeof(text), "ok\n"));
    tree_close(&tree);
}

/* The lines about the marks and DIR come before the line of the check. */
static void verify_once(const BuildTree *tree, const VerifyRow *row, int again)
{
    static const VerifyEvent calm;
    const VerifyEvent *event = again ? &calm : &row->event;
    VerifyEnd end = again ? row->next_end : row->end;
    RecordAfter after = again && end == V_FIRST ? AFTER_OWN : row->after;
    char text[512], want[512];
    int got, ok = 1, status = wanted_end(row->sample, end, want, sizeof(want));
    if (row->child && !again) {
        got = verify_child(tree, row);
    } else {
        got = verify_here(tree, row, event);
        ok = marks_hold(event, !again || end != V_REPLAY);
    }
    ok = dir_is(row, after) && ok;
    ok = verify_output(tree->state, text, sizeof(text), want) && ok;
    note_end(again ? row->next : row->name, ok && got == status, got, text);
}

/* The state of V6 e: the temporary file stays, and it is a second name of the record of A.
   The next run has the same PID, so its first temporary name is taken. It must use a
   different one, because a write through the old name changes the record of A. A is the
   maker of B, so dir_is looks at that record too. */
static void taken_name_checks(const char *base)
{
    static const VerifyRow fault = {"V6 i a fault in unlinkat", &sample_a, {0, 0, ON_UNLINK},
                                    V_RECORD, AFTER_OWN};
    static const VerifyRow next = {"V6 i B gets its record when the temporary name is taken",
                                   &sample_b, {0}, V_FIRST, AFTER_OWN};
    BuildTree tree;
    start_verify(base, fault.sample, &tree);
    verify_once(&tree, &fault, 0);
    strcpy(stayed, temporary);
    put_run(&tree, next.sample);
    verify_once(&tree, &next, 0);
    end_verify(&tree);
}

static void order_checks(const char *base)
{
    const VerifyRow *row = &verify_row[0];
    BuildTree tree;
    int ok;
    start_verify(base, row->sample, &tree);
    verify_here(&tree, row, &row->event);
    ok = !strcmp(calls_seen, "VFLUDP");
    note("V6 h the order of the calls", ok);
    if (!ok)
        printf("  calls %s, not VFLUDP\n", calls_seen);
    ok = points_seen == (AT_RECORD_SYNC | AT_LINK | AT_UNLINK | AT_DIR_SYNC) && !points_open;
    note("V6 h each signal waits in the four calls", ok);
    if (!ok)
        printf("  points %u seen, %u open\n", points_seen, points_open);
    end_verify(&tree);
}

static void verify_checks(const char *base)
{
    unsigned i;
    make_samples();
    for (i = 0; i < sizeof(verify_row)/sizeof(verify_row[0]); ++i) {
        const VerifyRow *row = &verify_row[i];
        BuildTree tree;
        start_verify(base, row->sample, &tree);
        NEED(!fchmod(records_dir, row->dir_mode ? row->dir_mode : 0700));
        if (row->dir_mode)
            note_closed(row->name, records_dir, ".", W_OK);
        verify_once(&tree, row, 0);
        NEED(!fchmod(records_dir, 0700));
        if (row->next)
            verify_once(&tree, row, 1);
        end_verify(&tree);
    }
    taken_name_checks(base);
    order_checks(base);
    verify_controls(base);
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
        code = check_pair(&proof, &reread, NULL, NULL, &detail);
    note_code("P2", " verify accepts the pair", code, SV_OK);
    shape_checks("P3");
    changed_statement("P4 the run identifier", RUN_AT);
    changed_statement("P4 a tag", PLAN_AT + 4 + n + 4);
    changed_statement("P4 the main root", proven.statement.n - ROOT_FIELD);
    proven.proof.data[proven.proof.n/2] ^= 1;
    note_code("P5", " a changed bit in the proof", check_pair(&proof, &reread, NULL, NULL, &detail),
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
    entry_bytes_checks();
    statement_checks();
    seal_checks();
    refusal_checks();
    success_checks();
    fault_checks();
    store_checks(argv[1]);
    place_checks(argv[1]);
    entry_checks(argv[1]);
    entry_place_checks(argv[1]);
    record_checks(argv[1]);
    record_dir_checks(argv[1]);
    verify_checks(argv[1]);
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
    start_entry_checks(argv[1]);
    hit_entry_checks(argv[1]);
    link_checks(argv[1]);
    entry_fault_checks(argv[1]);
    renamed_checks(argv[1]);
    copy_checks();
    total_checks();
    return report();
}
