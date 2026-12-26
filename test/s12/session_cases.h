/* The rows of the build --session cases. Data only: session_build.c has the
   steps. Each of the 29 names is in one list: rows or needs_real. */
#ifndef KILN_S12_SESSION_CASES_H
#define KILN_S12_SESSION_CASES_H

#define GRAPH "graph.kiln"
#define CYCLE "cycle.kiln"
#define TWICE "twice.kiln"

/* What is done in the work directory before the first step. */
typedef enum {
    PREP_NONE,
    PREP_EMPTY,    /* source 1 has no bytes */
    PREP_PLAIN,    /* one build of the target without --session */
    PREP_FULL,     /* target one with nine contents of source 1, then a tenth */
    PREP_SESSIONS, /* a plain build, new sources, then sessions with mode 0500 */
    PREP_LINKS     /* the same, but links has mode 0500 */
} Prep;

/* What is correct in the work directory after the last step. */
typedef enum {
    AFTER_ANY,
    AFTER_STAY,      /* each action entry from before the first step is the same */
    AFTER_NO_LINKS,  /* no links directory */
    AFTER_NO_SESSION /* no session file */
} After;

/* What a step with a session line does with output/.kiln/links. */
typedef enum {
    LINKS_SAME, /* no entry changes. A proof has no link */
    LINKS_NEW,  /* each action ran, so each entry is of this session */
    LINKS_USED, /* no entry changes. The proof has a link for each action */
    LINKS_MIXED /* slot 0 is a hit with a link. Slot 1 ran and has a new entry.
                   No old entry changes */
} Links;

/* What the test does after step 1. The first two changes are in the link entry
   of slot 0. */
typedef enum {
    CHANGE_NONE,
    CHANGE_BYTES, /* the edit, see edit.h. The mode stays 0600 */
    CHANGE_MODE,  /* the mode. The bytes stay the same */
    CHANGE_SOURCE /* source 2, also that of the twin. No link entry changes */
} ChangeKind;

typedef struct {
    ChangeKind kind;
    const char *edit; /* KEY: the key in the file name. B: field 3 */
    unsigned mode;
} Change;

enum { STEPS = 3 };
enum { ARG_SESSION = 1, ARG_FORCE = 2, ARG_DET = 4, ARG_KEEP = 8, ARG_EVENTS = 16, ARG_ALL = 31 };
/* PROOF_MS is only a guard against a hang. A good proof needs 2 minutes on a
   free machine and can need more than 15 minutes on a loaded one. The prover
   has no stop test, so N10 needs the same limit. */
enum { FAST_MS = 20000, PROOF_MS = 3600000 };
/* The exit and the two streams are those of the twin, which refuses the file. */
enum { AS_TWIN = -2 };

typedef struct {
    int args;
    int code;           /* the exit with these arguments */
    int twin;           /* the exit of the twin, which has no --session */
    const char *reason; /* the word of the session line. NULL: no such line */
    unsigned limit_ms;  /* 0: the row does not have this step */
    Links links;
} Step;

typedef struct {
    const char *name;
    Prep prep;
    const char *file;
    const char *target;
    const char *mark; /* send SIGINT when this file is there. NULL: no such signal */
    Step step[STEPS];
    After after;
    Change change;
    int stop_output; /* send SIGINT when the output has a byte, but not to the twin */
    int lost;        /* the output cannot be written, also that of the twin */
} Row;

#define NO_STEP {0, 0, 0, NULL, 0, LINKS_SAME}
/* The good run G06, a run with hits only and no good entry or with good entries,
   a run with one hit and one start, and the command with --force. */
#define FIRST {ARG_SESSION, 0, 0, "Proof", PROOF_MS, LINKS_NEW}
#define MISSING {ARG_SESSION, 1, 0, "LinkMissing", FAST_MS, LINKS_SAME}
#define LINKED {ARG_SESSION, 0, 0, "Proof", PROOF_MS, LINKS_USED}
#define MIXED {ARG_SESSION, 0, 0, "Proof", PROOF_MS, LINKS_MIXED}
#define FORCED {ARG_SESSION | ARG_FORCE, 0, 0, "Proof", PROOF_MS, LINKS_NEW}

/* N01: the case has an action with exit 1, but the test tool gives 7. The line
   has the status of the build and not the exit of the action.
   S5 has all options. S6 has two runs, so it has two run identifiers. S7 and S8
   lose the output and thus the session line: exit 130 has priority over exit 2,
   and the prover does not start. D1 has a proof of repeated steps. In D2 the
   third session has the links of the second one: to the first session. In D3
   the new source 2 starts slot 1 again, and slot 0 is a hit. The names that
   start with S or D are not in all_names. */
static const Row rows[] = {
    {"S5", PREP_NONE, GRAPH, "broken", NULL,
     {{ARG_ALL, 1, 1, "RunFailed", FAST_MS}, NO_STEP}, AFTER_ANY},
    {"S6", PREP_NONE, GRAPH, "broken", NULL,
     {{ARG_SESSION, 1, 1, "RunFailed", FAST_MS},
      {ARG_SESSION, 1, 1, "RunFailed", FAST_MS}, NO_STEP}, AFTER_ANY},
    {"S7", PREP_NONE, GRAPH, "paused", "output/.kiln/work.0/out/output/obj/c.o",
     {{ARG_SESSION, 130, 130, NULL, FAST_MS}, NO_STEP}, AFTER_NO_SESSION,
     {CHANGE_NONE, NULL, 0}, 0, 1},
    {"S8", PREP_NONE, GRAPH, "two", NULL,
     {{ARG_SESSION, 2, 2, NULL, FAST_MS}, NO_STEP}, AFTER_NO_SESSION,
     {CHANGE_NONE, NULL, 0}, 0, 1},
    {"D1", PREP_NONE, GRAPH, "two", NULL,
     {{ARG_SESSION | ARG_DET, 0, 0, "Proof", PROOF_MS, LINKS_NEW}, NO_STEP}, AFTER_ANY},
    {"D2", PREP_NONE, GRAPH, "two", NULL, {FIRST, LINKED, LINKED}, AFTER_ANY},
    {"D3", PREP_NONE, GRAPH, "two", NULL, {FIRST, MIXED, NO_STEP}, AFTER_ANY,
     {CHANGE_SOURCE, NULL, 0}},
    {"N01", PREP_NONE, GRAPH, "broken", NULL,
     {{ARG_SESSION, 1, 1, "RunFailed", FAST_MS}, NO_STEP}, AFTER_ANY},
    {"N02", PREP_NONE, GRAPH, "paused", "output/.kiln/work.0/out/output/obj/c.o",
     {{ARG_SESSION, 130, 130, "RunInterrupted", FAST_MS}, NO_STEP}, AFTER_ANY},
    {"N03", PREP_NONE, GRAPH, "nine", NULL,
     {{ARG_SESSION, 1, 0, "SourceLimit", FAST_MS}, NO_STEP}, AFTER_ANY},
    {"N04", PREP_FULL, GRAPH, "one", NULL,
     {{ARG_SESSION, 1, 0, "EntryLimit", FAST_MS}, NO_STEP}, AFTER_STAY},
    {"N06", PREP_EMPTY, GRAPH, "absent", NULL,
     {{ARG_SESSION, 1, 0, "CandidateAbsent", FAST_MS}, NO_STEP}, AFTER_ANY},
    {"N07", PREP_PLAIN, GRAPH, "two", NULL,
     {MISSING, FORCED, NO_STEP}, AFTER_ANY},
    {"N08", PREP_NONE, GRAPH, "two", NULL, {FIRST, MISSING, NO_STEP}, AFTER_ANY,
     {CHANGE_BYTES, "SET 40 32 B -> 99*32 ; SEAL", 0}},
    {"N10", PREP_NONE, GRAPH, "two", NULL,
     {{ARG_SESSION, 130, 0, "ProofInterrupted", PROOF_MS}, NO_STEP}, AFTER_NO_SESSION,
     {CHANGE_NONE, NULL, 0}, 1},
    {"N11", PREP_SESSIONS, GRAPH, "two", NULL,
     {{ARG_SESSION, 1, 0, "StoreFault", PROOF_MS}, NO_STEP}, AFTER_ANY},
    {"N12", PREP_FULL, GRAPH, "broken", NULL,
     {{ARG_SESSION, 1, 1, "RunFailed", FAST_MS}, NO_STEP}, AFTER_ANY},
    {"N13", PREP_PLAIN, GRAPH, "nine", NULL,
     {{ARG_SESSION, 1, 0, "SourceLimit", FAST_MS}, NO_STEP}, AFTER_ANY},
    {"N14", PREP_NONE, GRAPH, "two", NULL, {FIRST, MISSING, NO_STEP}, AFTER_ANY,
     {CHANGE_BYTES, "XOR 203 01", 0}},
    {"N15a", PREP_NONE, CYCLE, "two", NULL,
     {{ARG_SESSION, AS_TWIN, AS_TWIN, NULL, FAST_MS}, NO_STEP}, AFTER_NO_SESSION},
    {"N15b", PREP_NONE, TWICE, "two", NULL,
     {{ARG_SESSION, AS_TWIN, AS_TWIN, NULL, FAST_MS}, NO_STEP}, AFTER_NO_SESSION},
    {"N16", PREP_NONE, GRAPH, "two", NULL,
     {{0, 0, 0, NULL, FAST_MS}, NO_STEP}, AFTER_NO_LINKS},
    {"N18", PREP_LINKS, GRAPH, "two", NULL,
     {{ARG_SESSION, 0, 0, "Proof", PROOF_MS},
      MISSING, NO_STEP}, AFTER_ANY},
    {"N20", PREP_NONE, GRAPH, "two", NULL, {FIRST, MISSING, FORCED}, AFTER_ANY,
     {CHANGE_BYTES, "SET 7 1 31 -> 32 ; SEAL", 0}},
    {"N21", PREP_NONE, GRAPH, "two", NULL, {FIRST, MISSING, NO_STEP}, AFTER_ANY,
     {CHANGE_BYTES, "SET 8 32 KEY -> 72*32 ; SEAL", 0}},
    {"N22a", PREP_NONE, GRAPH, "two", NULL, {FIRST, MISSING, NO_STEP}, AFTER_ANY,
     {CHANGE_BYTES, "END 203", 0}},
    {"N22b", PREP_NONE, GRAPH, "two", NULL, {FIRST, MISSING, NO_STEP}, AFTER_ANY,
     {CHANGE_BYTES, "ADD 00", 0}},
    {"Z01", PREP_NONE, GRAPH, "two", NULL, {FIRST, MISSING, FORCED}, AFTER_ANY,
     {CHANGE_MODE, NULL, 0000}},
    {"Z02a", PREP_NONE, GRAPH, "two", NULL, {FIRST, LINKED, NO_STEP}, AFTER_ANY,
     {CHANGE_MODE, NULL, 0644}},
    {"Z02b", PREP_NONE, GRAPH, "two", NULL, {FIRST, LINKED, NO_STEP}, AFTER_ANY,
     {CHANGE_MODE, NULL, 0400}},
    {"Z11", PREP_NONE, GRAPH, "two", NULL, {FIRST, MISSING, NO_STEP}, AFTER_ANY,
     {CHANGE_BYTES, "SET 136 4 00000000 -> 08000000 ; SEAL", 0}}
};

/* Commands that have --session in a wrong place. FILE is the graph and TARGET
   is two. Each one is a usage error. */
enum { USAGE_WORDS = 3 };

typedef struct {
    const char *name;
    const char *word[USAGE_WORDS]; /* the operation and its options */
    const char *loc;               /* NULL: the operation has no LOC */
} Usage;

static const Usage usages[] = {
    {"S1", {"build", "--force", "--session"}, NULL},
    {"S2", {"build", "--session", "--session"}, NULL},
    {"S3", {"dry-run", "--session", NULL}, NULL},
    {"S4", {"explain", "--session", NULL}, "output/obj/a.o"}
};

typedef struct {
    const char *name;
    const char *why;
} Absent;

static const Absent needs_real[] = {
    {"N05", "no graph above 2048 rows is given"},
    {"N09", "a fault in the prover"},
    {"N17", "a short random read"},
    {"N19", "an interrupt at an exact time"},
    {"Z06", "the proof file of a real session"},
    {"Z07", "the proof file of a real session"},
    {"Z08", "the proof file of a real session"},
    {"Z09", "the proof file of a real session"}
};

static const char *const all_names[] = {
    "N01", "N02", "N03", "N04", "N05", "N06", "N07", "N08", "N09", "N10",
    "N11", "N12", "N13", "N14", "N15", "N16", "N17", "N18", "N19", "N20",
    "N21", "N22", "Z01", "Z02", "Z06", "Z07", "Z08", "Z09", "Z11"
};

#endif
