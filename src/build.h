#ifndef KILN_BUILD_H
#define KILN_BUILD_H

#include "finite.h"
#include "store.h"

/* All paths are logical. The source bit is part of the location. */
enum {
    BUILD_SLOTS = TRACE_BOUND,
    BUILD_ARGS = 16,
    BUILD_ENV = 8,
    BUILD_OUTPUTS = 8,
    BUILD_NAME = 16,
    BUILD_TEXT = 63,
    BUILD_DEPTH = 8,
    BUILD_ALPHABET = 65,
    BUILD_PATH = BUILD_NAME + 1 + BUILD_TEXT,
    BUILD_SOURCES = BUILD_SLOTS * BUILD_ARGS
};

typedef struct { char hex[HASH_LEN + 1]; } Digest;
typedef struct { char path[BUILD_PATH + 1]; int source; } Location;

typedef struct {
    char path[BUILD_TEXT + 2];
    Digest digest;
    int deterministic;
} BuildTool;

typedef enum { ARG_LITERAL, ARG_READ, ARG_WRITE, ARG_DISCOVER, ARG_PACK } ArgKind;
int build_read(ArgKind kind);
typedef struct {
    ArgKind kind;
    Location loc;
} BuildArg;
typedef struct {
    char name[BUILD_NAME + 1], value[BUILD_TEXT + 1];
} BuildBinding;
typedef struct {
    BuildTool tool;
    Location cwd;
    unsigned seconds, stdout_cap, stderr_cap;
    unsigned envc, argc;
    BuildBinding env[BUILD_ENV];
    BuildArg args[BUILD_ARGS];
} BuildCmd;
typedef struct {
    BuildCmd cmd;
    unsigned count;
    Location outputs[BUILD_OUTPUTS];
} BuildRule;

/* A checked effect carries its authority. Never infer access from the
   position of a path in a command string. */
typedef enum { ACT_READ, ACT_DIGEST, ACT_LIST, ACT_WRITE, ACT_REMOVE, ACT_SPAWN } ActKind;
enum { ACT_NAMES = 255, ACT_BYTES = 65535, ACT_FILE = 67108864, ACT_BLOCK = 16384 };
typedef struct {
    ActKind kind;
    BuildRule rule;
    Location loc;
    unsigned count;
    unsigned char bytes[ACT_BYTES];
} BuildAct;

int build_permits(const BuildRule *rule, ActKind op, const Location *loc);
void capture_effect(Kernel *k, Item *item, Global *g);
unsigned circuit_rows(Kernel *k, Item *item, Global *g);

typedef struct {
    unsigned count, capacity, workers, worker_cap;
    BuildRule rule[BUILD_SLOTS];
    /* Per slot, keep the representative, direct edges and rank. */
    unsigned keys, key[BUILD_SLOTS], needs[BUILD_SLOTS], rank[BUILD_SLOTS];
} BuildGraph;

typedef enum {
    BUILD_OK, BUILD_CAP, BUILD_MISSING, BUILD_CYCLE, BUILD_DUP_OUTPUT,
    BUILD_SOURCE, BUILD_UNDECLARED, BUILD_NO_OUTPUT, BUILD_REPEAT_OUTPUT,
    BUILD_EVENT, BUILD_REPEAT, BUILD_EARLY, BUILD_BUSY, BUILD_INACTIVE,
    BUILD_INCOMPLETE
} BuildFault;

typedef struct {
    unsigned a, b, length, loop[BUILD_SLOTS];
    const char *loc, *via[BUILD_SLOTS];
} BuildIssue;

typedef struct {
    unsigned count, batch[BUILD_SLOTS];
} BuildPlan;

typedef struct {
    Summary trace;
    unsigned peak, lane[BUILD_SLOTS], start[BUILD_SLOTS], finish[BUILD_SLOTS];
    unsigned done[BUILD_SLOTS], busy[2 * BUILD_SLOTS + 1];
} BuildRun;

int same_location(const Location *a, const Location *b);
int build_owner(const BuildGraph *g, const Location *loc, unsigned *index);
int same_action(const BuildRule *a, const BuildRule *b);
BuildFault build_rule(const BuildRule *r, BuildIssue *issue);
BuildFault build_graph(BuildGraph *g, BuildIssue *issue);
BuildFault build_schedule(const BuildGraph *g, const char *events, BuildRun *run,
                          BuildIssue *issue);
int build_plan(const BuildGraph *g, BuildPlan *plan);

/* Names belong to the request, never to a graph label or a key. */
typedef struct PlanRequest {
    const char *target;
    int found;
    BuildGraph graph;
    BuildPlan steps;
    char name[BUILD_SLOTS][MAX_NAME + 1];
    struct SlotNames *names;
    BuildAct *effect;
    int circuit;
} PlanRequest;

void print_plan(const PlanRequest *request);

/* The reference uses explicit input and output digests. A snapshot
   holds one previous successful result per action. */
typedef struct {
    Location loc;
    Digest digest;
    unsigned time;
} ModelFile;

typedef enum {
    SUCCESS, TOOL_FAILED, INTERRUPTED, UNDECLARED_WRITE,
    MISSING_OUTPUT, DUPLICATE_WRITE, MISSING_SOURCE, BLOCKED
} ModelStatus;

typedef struct {
    ModelStatus status;
    unsigned count;
    ModelFile writes[BUILD_OUTPUTS];
} ModelOutcome;

typedef struct {
    int present;
    Digest key, command, tool;
    unsigned inputs, count;
    ModelFile reads[BUILD_ARGS], outputs[BUILD_OUTPUTS];
} ModelEntry;

typedef struct { ModelEntry entry[BUILD_SLOTS]; } ModelStore;
typedef struct {
    ModelStore prior;
    unsigned count;
    ModelFile source[BUILD_SOURCES];
    ModelOutcome outcome[BUILD_SLOTS];
} ModelInput;

typedef enum {
    NO_ENTRY, HIT, SOURCE_CHANGED, TOOL_CHANGED, CMD_CHANGED,
    UPSTREAM_CHANGED, VOLATILE_TOOL
} ReasonKind;
typedef struct {
    ReasonKind kind;
    char name[BUILD_PATH + 1];
    Digest old, now;
} ModelReason;
typedef struct {
    unsigned will, may, hit, blocked;
} Prediction;
typedef struct {
    ModelStore store;
    unsigned peak, executed, hits, failed, finished, blocked;
    Summary trace;
    ModelStatus status[BUILD_SLOTS];
    ModelReason reason[BUILD_SLOTS];
} ModelResult;

int model_predict(const BuildGraph *g, const ModelInput *input, Prediction *p);
int model_run(const BuildGraph *g, const ModelInput *input, const char *word,
              ModelResult *result);
int model_equal(const ModelStore *a, const ModelStore *b);
const ModelEntry *model_outputs(const BuildGraph *g, const ModelStore *s, unsigned slot);

#endif
