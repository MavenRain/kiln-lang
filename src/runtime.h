#ifndef KILN_RUNTIME_H
#define KILN_RUNTIME_H

#include "proc.h"

enum {
    ROOT_BYTES = 640, HOST_BYTES = 1024,
    MANIFEST_BYTES = BUILD_ARGS * (BUILD_PATH + 1),
    STAGE_ENTRIES = 512, PACK_FILES = 64
};

typedef struct {
    int root, state;
    char base[ROOT_BYTES + 1];
} BuildTree;

typedef enum { TREE_QUERY, TREE_BUILD, TREE_EFFECT } TreeMode;

typedef struct {
    Location loc;
    Digest digest;
} Artifact;

typedef struct {
    char name[BUILD_NAME + 1];
    Digest digest;
} EnvValue;

/* Slot numbers never enter this record. Input, presence and discovery
   bits refer to the read vector, including repeated arguments. */
typedef struct {
    Digest key, snapshot, command, pattern, tool;
    unsigned envc, inputs, count, candidates, available, found;
    EnvValue env[BUILD_ENV];
    Artifact reads[BUILD_ARGS], outputs[BUILD_OUTPUTS];
} ActionRecord;

void key_fields(const BuildRule *rule, ActionRecord *row);
int key_finish(ActionRecord *row);
void key_family(const ActionRecord *row, Digest *family);

typedef enum {
    RUN_OK, RUN_BLOCKED, RUN_FILE, RUN_TOOL, RUN_EXIT, RUN_SIGNAL,
    RUN_SPAWN, RUN_TIMEOUT, RUN_OVER, RUN_INTERRUPT, RUN_UNDECLARED,
    RUN_MISSING, RUN_DISCOVERY, RUN_DIFFER, RUN_CACHE, RUN_CHANGED
} ActionStatus;

typedef struct {
    char name[PACK_FILES][BUILD_TEXT + 1];
    Digest file[PACK_FILES], response;
    unsigned count;
} SourcePack;

typedef struct {
    Proc proc;
    SourcePack pack;
    int fd;
    char stage[20];
    FsCode error;
} ActionJob;

FsCode tree_open(BuildTree *tree, const char *dir, TreeMode mode);
void tree_close(BuildTree *tree);
FsCode check_pack(int root, const char *path);
ActionStatus stage_start(BuildTree *tree, ActionJob *job, unsigned slot,
                         const BuildRule *rule, const ActionRecord *row);
ActionStatus stage_result(ActionJob *job, const BuildRule *rule, ActionRecord *row);
FsCode stage_close(BuildTree *tree, ActionJob *job);

int cache_find(BuildTree *tree, const ActionRecord *probe, ActionRecord *hit);
int cache_last(BuildTree *tree, const ActionRecord *probe, ActionRecord *old);
FsCode cache_upload(BuildTree *tree, const ActionJob *job, const ActionRecord *row);
FsCode cache_install(BuildTree *tree, const ActionRecord *row, int reusable,
                     volatile sig_atomic_t *stop, void (*observe)(unsigned));
FsCode cache_recover(BuildTree *tree);
FsCode cache_inspect(BuildTree *tree);

typedef enum {
    WHY_HIT, WHY_PENDING, WHY_BLOCKED, WHY_NONE_FOUND, WHY_TOOL,
    WHY_COMMAND, WHY_ENV, WHY_SOURCE, WHY_DISCOVERY, WHY_UPSTREAM, WHY_FORCE
} FileReason;

typedef struct {
    FileReason kind;
    char name[BUILD_PATH + 9];
    unsigned owner;
    Digest old, now;
} Explanation;

typedef struct {
    ActionRecord row;
    Explanation reason;
    ActionStatus status;
    FsCode error;
    unsigned starts;
    ProcResult result;
} LiveStep;

typedef enum {
    EV_BEGIN, EV_OWN, EV_START, EV_EXIT, EV_OK, EV_FAIL, EV_BLOCK
} EventKind;

typedef struct {
    EventKind kind;
    unsigned key, lane, attempt, busy, children;
} RunEvent;

typedef enum { WAITING, READY, ACTIVE, COMPLETED, FAILED, NOT_RUN } WorkState;
typedef enum {
    PH_SNAPSHOT, PH_LAUNCH, PH_WAIT, PH_STREAM, PH_EXIT, PH_VALIDATE,
    PH_REPEAT, PH_UPLOAD, PH_BETWEEN
} RunPhase;

enum { RUN_EVENTS = 8 * BUILD_SLOTS };

typedef struct {
    Prediction prediction;
    ActionStatus status;
    FsCode error;
    unsigned executed, starts, hits, done, failed;
    LiveStep step[BUILD_SLOTS];
    char visits[4 * BUILD_SLOTS + 1];
    BuildRun trace;
    WorkState state[BUILD_SLOTS];
    unsigned first_failure, peak, child_peak, count;
    size_t storage;
    RunEvent events[RUN_EVENTS];
} LiveRun;

typedef struct {
    int force, repeat;
    volatile sig_atomic_t *stop;
    /* Only the S6 tests supply fixed batches. */
    const BuildPlan *control;
    int keep_going, events;
    /* Local test observations. No command can set these callbacks. */
    void (*phase)(RunPhase, unsigned);
    void (*journal)(unsigned);
} RunOptions;

ActionStatus stage_launch(BuildTree *tree, ActionJob *job, unsigned slot,
                          const BuildRule *r, const ActionRecord *row,
                          const RunOptions *options);
ActionStatus stage_validate(ActionJob *job, const BuildRule *rule, ActionRecord *row,
                            const RunOptions *options, unsigned key);

enum {
    RUN_FIXED = 2097152, RUN_STACK = 8388608, RUN_WORKER = 393216
};
int runner_total(size_t base, size_t unit, size_t count, size_t *bytes);
int runner_bound(const BuildGraph *g, size_t *bytes);

unsigned impact_files(const BuildGraph *g, const Location *loc);
const ActionRecord *live_outputs(const BuildGraph *g, const LiveRun *run, unsigned slot);
void predict_files(BuildTree *tree, const BuildGraph *g, const RunOptions *options,
                   LiveRun *run);
void execute_files(BuildTree *tree, const BuildGraph *g, const RunOptions *options,
                   LiveRun *run);
ActionStatus probe_tool(BuildTree *tree, const BuildRule *rule,
                        volatile sig_atomic_t *stop, LiveStep *step);

typedef enum { DRY_RUN, FILE_BUILD, EXPLAIN, IMPACT, PERFORM, MEMORY } FileOp;
typedef struct {
    FileOp op;
    int session; /* build --session. A runner never sets it. */
    const char *root, *file, *target, *location;
    RunOptions options;
} Invocation;

int file_arguments(int argc, char **argv, Invocation *inv);
int file_begin(Invocation *inv);
int file_end(int status);
/* Return -1 for an unknown location. Nothing is printed then. */
int plan_command(const PlanRequest *p, Invocation *inv);
#ifndef KILN_NATIVE
/* The inventory of a session. A count above CACHE_LIST means too many entries. */
enum { CACHE_LIST = 8 };
typedef struct {
    Digest key, snapshot, output[BUILD_OUTPUTS];
    unsigned count;
} CacheEntry;
typedef struct {
    unsigned count;
    CacheEntry entry[CACHE_LIST];
} CacheList;
FsCode cache_list(BuildTree *tree, volatile sig_atomic_t *stop, CacheList *list);

/* One session, in runproof.c. The caller holds the writer lock from before
   session_begin until after session_end. */
typedef struct SessionWork SessionWork;
/* NULL means the fault has been reported. Exit with 1. Otherwise pass the
   recovery result to the runner under the same lock as the inventory. */
SessionWork *session_begin(BuildTree *tree, const RunOptions *o, FsCode *recovery);
void execute_recovered(BuildTree *tree, const BuildGraph *g, const RunOptions *o,
                       LiveRun *run, FsCode recovery);
/* Each reply line of a session command is one part. So hold an interrupt before
   its first byte, and flush the line before the mask comes back. */
void reply_begin(sigset_t *old);
void reply_end(const sigset_t *old);
/* Write the session line, free the work and give the exit code. The build reply
   is out before this call. */
int session_end(SessionWork *w, BuildTree *tree, const BuildGraph *g, const RunOptions *o,
                const LiveRun *run, const char *status);
int file_command(File *file, Invocation *inv);
#else
int native_main(int argc, char **argv, const unsigned char *table, size_t size);
#endif

#endif
