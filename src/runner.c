/* Rank traversal for the file model. The graph and its finite indices
   come from the checker. Only verified content enters an action key. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include "runtime.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define BIT(i) (1u << (i))

int runner_total(size_t base, size_t unit, size_t count, size_t *bytes)
{
    if (!unit || count > ((size_t)-1 - base) / unit)
        return 0;
    *bytes = base + unit * count;
    return 1;
}

int runner_bound(const BuildGraph *g, size_t *bytes)
{
    return g->count <= g->capacity && g->capacity <= BUILD_SLOTS &&
           g->workers && g->workers <= g->worker_cap && g->worker_cap <= BUILD_SLOTS &&
           runner_total(RUN_FIXED + RUN_STACK, RUN_WORKER, g->workers, bytes);
}

const ActionRecord *live_outputs(const BuildGraph *g, const LiveRun *run, unsigned slot)
{
    if (slot >= g->count || !(run->done & BIT(g->key[slot])))
        return NULL;
    return &run->step[g->key[slot]].row;
}

unsigned impact_files(const BuildGraph *g, const Location *loc)
{
    unsigned i, rank, reached = 0;
    /* Start at direct readers. Append the outgoing edges on the right. */
    for (i = 0; i < g->count; ++i)
        if ((g->keys & BIT(i)) && build_permits(&g->rule[i], ACT_READ, loc))
            reached |= BIT(i);
    for (rank = 0; rank < g->count; ++rank)
        for (i = 0; i < g->count; ++i)
            if (g->rank[i] == rank && (g->needs[i] & reached))
                reached |= BIT(i);
    return reached;
}

static void difference(Explanation *e, FileReason kind, const char *name,
                       const Digest *old, const Digest *now)
{
    e->kind = kind;
    if (name)
        strcpy(e->name, name);
    if (old)
        e->old = *old;
    if (now)
        e->now = *now;
}

static int env_reason(Explanation *e, const ActionRecord *a, const ActionRecord *b)
{
    unsigned i;
    for (i = 0; i < a->envc || i < b->envc; ++i) {
        const EnvValue *x = i < a->envc ? &a->env[i] : NULL;
        const EnvValue *y = i < b->envc ? &b->env[i] : NULL;
        int order = !x ? 1 : !y ? -1 : strcmp(x->name, y->name);
        if (order || strcmp(x->digest.hex, y->digest.hex)) {
            difference(e, WHY_ENV, order > 0 ? y->name : x->name,
                       order > 0 ? NULL : &x->digest, order < 0 ? NULL : &y->digest);
            return 1;
        }
    }
    return 0;
}

static int input_reason(Explanation *e, const BuildGraph *g, FileReason kind,
                        const ActionRecord *a, const ActionRecord *b)
{
    unsigned i;
    for (i = 0; i < b->inputs; ++i) {
        const Artifact *x = &a->reads[i], *y = &b->reads[i];
        FileReason what = !y->loc.source ? WHY_UPSTREAM :
                          (b->candidates & BIT(i)) ? WHY_DISCOVERY : WHY_SOURCE;
        if (kind == what && strcmp(x->digest.hex, y->digest.hex)) {
            char name[FS_PATH];
            if (fs_location(&y->loc, name) != FS_OK)
                return 0;
            difference(e, what, name, &x->digest, &y->digest);
            if (what == WHY_UPSTREAM)
                e->owner = build_owner(g, &y->loc, NULL);
            return 1;
        }
    }
    return 0;
}

static void miss(BuildTree *tree, const BuildGraph *g, unsigned slot, LiveStep *s)
{
    ActionRecord old;
    const ActionRecord *r = &s->row;
    Explanation *e = &s->reason;
    e->kind = WHY_NONE_FOUND;
    if (!cache_last(tree, r, &old))
        return;
    if (strcmp(old.tool.hex, r->tool.hex)) {
        difference(e, WHY_TOOL, g->rule[slot].cmd.tool.path, &old.tool, &r->tool);
    } else if (strcmp(old.pattern.hex, r->pattern.hex)) {
        difference(e, WHY_COMMAND, NULL, &old.pattern, &r->pattern);
    } else if (env_reason(e, &old, r) ||
               input_reason(e, g, WHY_SOURCE, &old, r) ||
               input_reason(e, g, WHY_DISCOVERY, &old, r)) {
        return;
    } else {
        input_reason(e, g, WHY_UPSTREAM, &old, r);
    }
}

static ActionStatus snapshot(BuildTree *tree, const BuildRule *rule,
                             const BuildGraph *g, LiveRun *run, LiveStep *s)
{
    const BuildTool *tool = &rule->cmd.tool;
    ActionRecord *row = &s->row;
    char path[FS_PATH];
    unsigned i;
    Digest actual;
    key_fields(rule, row);
    s->error = fs_location(&rule->cmd.cwd, path);
    for (i = 0; i < row->count && s->error == FS_OK; ++i) {
        s->error = fs_location(&row->outputs[i].loc, path);
        if (g && s->error == FS_OK) {
            int fd;
            s->error = fs_file(tree->root, path, &fd);
            if (s->error == FS_NOT_FOUND)
                s->error = FS_OK;
            else if (s->error == FS_OK)
                close(fd);
        }
    }
    if (s->error != FS_OK)
        return RUN_FILE;
    snprintf(path, sizeof(path), "bin%s", tool->path);
    s->error = fs_digest(tree->root, path, &actual);
    if (s->error == FS_OK && faccessat(tree->root, path, X_OK, 0))
        s->error = fs_error(errno);
    if (s->error != FS_OK || strcmp(tool->digest.hex, actual.hex))
        return RUN_TOOL;
    for (i = 0; i < rule->cmd.argc; ++i) {
        const BuildArg *arg = &rule->cmd.args[i];
        if (arg->kind == ARG_PACK) {
            s->error = fs_location(&arg->loc, path);
            if (s->error == FS_OK)
                s->error = check_pack(tree->root, path);
            if (s->error != FS_OK)
                return RUN_FILE;
        }
    }
    for (i = 0; i < row->inputs; ++i) {
        Artifact *a = &row->reads[i];
        if (a->loc.source || !g) {
            s->error = fs_location(&a->loc, path);
            if (s->error == FS_OK)
                s->error = fs_digest(tree->root, path, &a->digest);
            if (s->error == FS_NOT_FOUND && (row->candidates & BIT(i))) {
                s->error = FS_OK;
                continue;
            }
            if (s->error != FS_OK)
                return RUN_FILE;
        } else {
            unsigned j;
            int owner = build_owner(g, &a->loc, &j);
            if (owner < 0)
                return RUN_BLOCKED;
            if (!((run->done | run->prediction.hit) & BIT(owner)))
                continue;
            a->digest = run->step[owner].row.outputs[j].digest;
        }
        row->available |= BIT(i);
    }
    return RUN_OK;
}

static ActionStatus inspect(BuildTree *tree, const BuildGraph *g, const RunOptions *o,
                            LiveRun *run, unsigned i, int dry)
{
    LiveStep *s = &run->step[i];
    const BuildRule *r = &g->rule[i];
    int forced = o->force || !r->cmd.tool.deterministic;
    unsigned ready = dry ? run->prediction.hit : run->done;
    ActionRecord hit;
    s->reason.kind = WHY_BLOCKED;
    if (g->needs[i] & run->prediction.blocked)
        return RUN_BLOCKED;
    s->status = snapshot(tree, r, g, run, s);
    if (s->status != RUN_OK)
        return s->status;
    if (g->needs[i] & ~ready) {
        if (!dry)
            return RUN_BLOCKED;
        s->reason.kind = WHY_PENDING;
        return RUN_OK;
    }
    if (!key_finish(&s->row))
        return RUN_BLOCKED;
    if (forced) {
        difference(&s->reason, WHY_FORCE, r->cmd.tool.path, NULL, NULL);
    } else if (cache_find(tree, &s->row, &hit)) {
        s->reason.kind = WHY_HIT;
        s->row = hit;
    } else {
        miss(tree, g, i, s);
    }
    return RUN_OK;
}

/* The bound trees share a volume. Observe case folding without
   creating a probe. A runnable target always has a bin directory. */
static int same_dir(int root, const char *a, const char *b)
{
    struct stat x, y;
    return !fstatat(root, a, &x, AT_SYMLINK_NOFOLLOW) &&
           !fstatat(root, b, &y, AT_SYMLINK_NOFOLLOW) &&
           S_ISDIR(x.st_mode) && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
}

static int alias(const Location *a, const Location *b)
{
    size_t n;
    if (a->source != b->source || !strcmp(a->path, b->path))
        return 0;
    n = strcspn(a->path, "/");
    return !strcasecmp(a->path, b->path) ||
           (n == strcspn(b->path, "/") && !strncasecmp(a->path, b->path, n) &&
            strncmp(a->path, b->path, n));
}

static int ancestor(const Location *a, const Location *b, int folded)
{
    size_t n = strlen(a->path);
    return n < strlen(b->path) && b->path[n] == '/' &&
           !(folded ? strncasecmp(a->path, b->path, n) : strncmp(a->path, b->path, n));
}

static int bind_files(BuildTree *tree, const BuildGraph *g, LiveRun *run)
{
    const Location *all[BUILD_SLOTS * (1 + BUILD_ARGS + BUILD_OUTPUTS)];
    unsigned n = 0, i, j, first;
    int folded = same_dir(tree->root, "bin", "BIN") ||
                 same_dir(tree->root, "output", "OUTPUT") ||
                 same_dir(tree->root, "source", "SOURCE");
    for (i = 0; i < g->count; ++i) {
        const BuildRule *r = &g->rule[i];
        if (!(g->keys & BIT(i)))
            continue;
        all[n++] = &r->cmd.cwd;
        for (j = 0; j < r->cmd.argc; ++j) {
            const BuildArg *a = &r->cmd.args[j];
            if (build_read(a->kind))
                all[n++] = &a->loc;
        }
    }
    first = n;
    for (i = 0; i < g->count; ++i)
        if (g->keys & BIT(i))
            for (j = 0; j < g->rule[i].count; ++j)
                all[n++] = &g->rule[i].outputs[j];
    for (i = first; i < n; ++i)
        for (j = first; j < i; ++j)
            if (ancestor(all[i], all[j], folded) || ancestor(all[j], all[i], folded)) {
                run->status = RUN_FILE;
                run->error = FS_NOT_DIR;
                return 0;
            }
    if (!folded)
        return 1;
    for (i = 0; i < n; ++i)
        for (j = 0; j < i; ++j)
            if (alias(all[i], all[j])) {
                run->status = RUN_FILE;
                run->error = FS_OUTSIDE;
                return 0;
            }
    return 1;
}

static void block_all(const BuildGraph *g, LiveRun *run)
{
    unsigned i;
    for (i = 0; i < g->count; ++i) {
        run->step[i].reason.kind = WHY_BLOCKED;
        run->step[i].status = run->status;
        run->step[i].error = run->error;
    }
}

void predict_files(BuildTree *tree, const BuildGraph *g, const RunOptions *o, LiveRun *run)
{
    unsigned rank, i;
    Prediction *p = &run->prediction;
    memset(run, 0, sizeof(*run));
    run->error = cache_inspect(tree);
    if (run->error != FS_OK)
        run->status = RUN_CACHE;
    if (run->status != RUN_OK || !bind_files(tree, g, run)) {
        p->blocked = g->keys;
        block_all(g, run);
        return;
    }
    for (rank = 0; rank < g->count; ++rank) {
        for (i = 0; i < g->count; ++i) {
            LiveStep *s = &run->step[i];
            if (!(g->keys & BIT(i)) || g->rank[i] != rank)
                continue;
            s->status = inspect(tree, g, o, run, i, 1);
            if (s->status != RUN_OK)
                p->blocked |= BIT(i);
            else if (s->reason.kind == WHY_PENDING)
                p->may |= BIT(i);
            else if (s->reason.kind == WHY_HIT)
                p->hit |= BIT(i);
            else
                p->will |= BIT(i);
        }
    }
}

static int checked_order(const BuildGraph *g, const BuildPlan *control)
{
    BuildGraph actual = *g;
    BuildIssue issue;
    unsigned i, b, rank = 0, done = 0;
    if (build_graph(&actual, &issue) != BUILD_OK || actual.keys != g->keys)
        return 0;
    for (i = 0; i < g->count; ++i)
        if (actual.key[i] != g->key[i] || actual.rank[i] != g->rank[i] ||
            actual.needs[i] != g->needs[i])
            return 0;
    if (!control)
        return 1;
    if (control->count > g->count)
        return 0;
    for (b = 0; b < control->count; ++b) {
        unsigned mask = control->batch[b], n = 0;
        if (!mask || (mask & (~g->keys | done)))
            return 0;
        for (i = 0; i < g->count; ++i) {
            if (!(mask & BIT(i)))
                continue;
            if ((g->needs[i] & ~done) || g->rank[i] < rank ||
                (n && rank != g->rank[i]) || ++n > g->workers)
                return 0;
            rank = g->rank[i];
        }
        done |= mask;
    }
    return done == g->keys;
}

/* Record the visit, including hits, separately from exec and repeats.
   A checked order contains each representative once. An interruption
   can leave an open prefix but cannot contribute a complete Trace. */
static void event(LiveRun *run, char sign, unsigned i)
{
    size_t n = strlen(run->visits);
    run->visits[n] = sign;
    run->visits[n + 1] = '0' + i;
    run->visits[n + 2] = 0;
}

/* The coordinator owns all admissions, records and journal changes.
   A lane stays reserved through both samples of one decision. */
typedef struct {
    unsigned key, attempt;
    ActionJob jobs[2];
    ActionRecord sample;
} Worker;

typedef struct {
    BuildTree *tree;
    const BuildGraph *g;
    const RunOptions *options;
    LiveRun *run;
    Worker *lane;
    unsigned busy, owned, waiting, allowed, batch;
} Coordinator;

enum { FIXED_BYTES = sizeof(LiveRun) + sizeof(PlanRequest) + sizeof(BuildTree) +
                     sizeof(Invocation) + sizeof(Coordinator) };
typedef char FixedFits[FIXED_BYTES <= RUN_FIXED ? 1 : -1];
typedef char WorkerFits[sizeof(Worker) <= RUN_WORKER ? 1 : -1];

static void phase(const Coordinator *c, RunPhase point, unsigned key)
{
    if (c->options->phase)
        c->options->phase(point, key);
}

static unsigned lane_count(unsigned mask)
{
    unsigned n = 0;
    for (; mask; mask &= mask - 1)
        ++n;
    return n;
}

static void record(Coordinator *c, EventKind kind, unsigned key,
                   unsigned lane, unsigned attempt)
{
    LiveRun *r = c->run;
    RunEvent *e;
    unsigned peak;
    /* Each key has one begin, at most two (own, start, exit) triples
       and one close. A key with no visit has only a block. */
    if (r->count >= RUN_EVENTS) {
        r->status = RUN_BLOCKED;
        return;
    }
    e = &r->events[r->count++];
    *e = (RunEvent){kind, key, lane, attempt, c->busy, c->owned};
    peak = lane_count(c->busy);
    if (peak > r->peak)
        r->peak = peak;
    peak = lane_count(c->owned);
    if (peak > r->child_peak)
        r->child_peak = peak;
}

static unsigned least(const BuildGraph *g, unsigned set)
{
    unsigned i, key = BUILD_SLOTS;
    for (i = 0; i < g->count; ++i)
        if ((set & BIT(i)) && (key == BUILD_SLOTS || g->rank[i] < g->rank[key]))
            key = i;
    return key;
}

static unsigned ready(Coordinator *c)
{
    unsigned i, set = 0;
    for (i = 0; i < c->g->count; ++i) {
        if ((c->waiting & BIT(i)) && !(c->g->needs[i] & ~c->run->done)) {
            c->run->state[i] = READY;
            set |= BIT(i);
        }
    }
    return least(c->g, set & c->allowed);
}

static int same_sample(const ActionRecord *a, const ActionRecord *b)
{
    unsigned j;
    if (a->found != b->found || a->count != b->count)
        return 0;
    for (j = 0; j < a->count; ++j)
        if (strcmp(a->outputs[j].digest.hex, b->outputs[j].digest.hex))
            return 0;
    return 1;
}

static void complete(Coordinator *c, unsigned lane)
{
    LiveRun *r = c->run;
    Worker *w = &c->lane[lane];
    unsigned i = w->key, j;
    LiveStep *s = &r->step[i];
    const RunOptions *o = c->options;
    if (s->status == RUN_OK && w->attempt && !*o->stop) {
        if (!key_finish(&s->row))
            s->status = RUN_DISCOVERY;
        else {
            phase(c, PH_UPLOAD, i);
            if (!*o->stop) {
                s->error = cache_upload(c->tree, &w->jobs[0], &s->row);
                if (s->error != FS_OK)
                    s->status = RUN_CACHE;
            }
        }
    }
    for (j = 0; j < w->attempt; ++j) {
        FsCode code = stage_close(c->tree, &w->jobs[j]);
        if (code != FS_OK && s->status == RUN_OK) {
            s->error = code;
            s->status = RUN_FILE;
        }
    }
    if (*o->stop)
        s->status = RUN_INTERRUPT;
    if (s->status == RUN_OK) {
        int reusable = c->g->rule[i].cmd.tool.deterministic;
        s->error = cache_install(c->tree, &s->row, reusable, o->stop, o->journal);
        if (s->error != FS_OK)
            s->status = *o->stop ? RUN_INTERRUPT : RUN_CACHE;
    }
    c->busy &= ~BIT(lane);
    if (s->status == RUN_OK) {
        r->done |= BIT(i);
        if (s->reason.kind == WHY_HIT)
            r->hits |= BIT(i);
        r->state[i] = COMPLETED;
        event(r, '-', i);
        record(c, EV_OK, i, lane, 0);
        phase(c, PH_BETWEEN, i);
    } else {
        r->failed |= BIT(i);
        r->state[i] = FAILED;
        if (r->first_failure == BUILD_SLOTS) {
            r->first_failure = i;
            r->status = s->status;
            r->error = s->error;
        }
        record(c, EV_FAIL, i, lane, 0);
    }
}

static void launch(Coordinator *c, unsigned lane)
{
    Worker *w = &c->lane[lane];
    unsigned i = w->key, index = w->attempt++;
    LiveStep *s = &c->run->step[i];
    ActionJob *job = &w->jobs[index];
    if (index)
        w->sample = s->row;
    s->status = stage_launch(c->tree, job, i + index * BUILD_SLOTS,
                             &c->g->rule[i], index ? &w->sample : &s->row, c->options);
    s->error = job->error;
    if (s->status == RUN_OK) {
        if (job->proc.pid) {
            c->owned |= BIT(lane);
            record(c, EV_OWN, i, lane, w->attempt);
            return;
        }
        s->result = job->proc.result;
        s->status = RUN_SPAWN;
    }
    complete(c, lane);
}

static void admit(Coordinator *c, unsigned lane, unsigned i)
{
    LiveRun *r = c->run;
    LiveStep *s = &r->step[i];
    Worker *w = &c->lane[lane];
    w->key = i;
    w->attempt = 0;
    c->waiting &= ~BIT(i);
    c->busy |= BIT(lane);
    r->state[i] = ACTIVE;
    event(r, '+', i);
    record(c, EV_BEGIN, i, lane, 0);
    if (r->prediction.may & BIT(i))
        s->status = inspect(c->tree, c->g, c->options, r, i, 0);
    if (s->status != RUN_OK || *c->options->stop)
        complete(c, lane);
    else if (s->reason.kind != WHY_HIT)
        launch(c, lane);
    else if (!c->options->control)
        complete(c, lane);
    /* A controlled batch retains a hit until its specified finish. */
}

static void pump(Coordinator *c, int wait)
{
    Proc *batch[BUILD_SLOTS];
    unsigned lane, n = 0;
    for (lane = 0; lane < c->g->workers; ++lane) {
        if (c->owned & BIT(lane)) {
            Worker *w = &c->lane[lane];
            Proc *p = &w->jobs[w->attempt - 1].proc;
            if (!p->pid || (p->started && c->run->step[w->key].starts < w->attempt))
                wait = 0;
            batch[n++] = p;
        }
    }
    if (n)
        proc_service(batch, n, c->options->stop, wait);
}

static void progress(void *context)
{
    Coordinator *c = context;
    if (c->owned)
        pump(c, 0);
}

/* A file callback can collect an exit while a different lane
   publishes. Settle it before admitting more work. */
static int pending_exit(const Coordinator *c)
{
    unsigned lane;
    for (lane = 0; lane < c->g->workers; ++lane) {
        if (c->owned & BIT(lane)) {
            const Worker *w = &c->lane[lane];
            const Proc *p = &w->jobs[w->attempt - 1].proc;
            if (!p->pid || p->ended)
                return 1;
        }
    }
    return 0;
}

/* Freeze the ready exits for one observation. File work on one
   result can drain other streams. Report those exits next time. */
static void observe(Coordinator *c)
{
    unsigned lane, set = 0, ended = 0, seat[BUILD_SLOTS];
    for (lane = 0; lane < c->g->workers; ++lane) {
        Worker *w = &c->lane[lane];
        if (c->busy & BIT(lane)) {
            seat[w->key] = lane;
            if (c->owned & BIT(lane))
                set |= BIT(w->key);
        }
    }
    while (set) {
        unsigned i = least(c->g, set);
        Worker *w = &c->lane[seat[i]];
        Proc *p = &w->jobs[w->attempt - 1].proc;
        LiveStep *s = &c->run->step[i];
        set &= ~BIT(i);
        if (p->started && s->starts < w->attempt) {
            ++s->starts;
            ++c->run->starts;
            c->run->executed |= BIT(i);
            record(c, EV_START, i, seat[i], w->attempt);
            phase(c, PH_WAIT, i);
        }
        if (p->result.out.count && p->result.err.count)
            phase(c, PH_STREAM, i);
        if (!p->pid) {
            c->owned &= ~BIT(seat[i]);
            record(c, EV_EXIT, i, seat[i], w->attempt);
            phase(c, PH_EXIT, i);
            ended |= BIT(i);
        }
    }
    if (c->options->control) {
        if (c->owned)
            return;
        for (lane = 0; lane < c->g->workers; ++lane)
            if (c->busy & BIT(lane))
                ended |= BIT(c->lane[lane].key);
    }
    while (ended) {
        unsigned i = least(c->g, ended);
        Worker *w = &c->lane[seat[i]];
        LiveStep *s = &c->run->step[i];
        ended &= ~BIT(i);
        if (w->attempt) {
            ActionJob *job = &w->jobs[w->attempt - 1];
            ActionRecord *row = w->attempt == 1 ? &s->row : &w->sample;
            s->status = stage_validate(job, &c->g->rule[i], row, c->options, i);
            s->error = job->error;
            if (w->attempt == 1 || s->status != RUN_OK)
                s->result = job->proc.result;
            if (s->status == RUN_OK && w->attempt == 2 && !same_sample(&s->row, row))
                s->status = RUN_DIFFER;
            if (s->status == RUN_OK && w->attempt == 1 && c->options->repeat &&
                !*c->options->stop) {
                phase(c, PH_REPEAT, i);
                if (!*c->options->stop) {
                    launch(c, seat[i]);
                    continue;
                }
            }
        }
        complete(c, seat[i]);
    }
}

static void schedule(Coordinator *c)
{
    const RunOptions *o = c->options;
    const BuildGraph *g = c->g;
    LiveRun *r = c->run;
    unsigned i;
    c->waiting = g->keys;
    c->allowed = g->keys;
    phase(c, PH_SNAPSHOT, 0);
    for (;;) {
        if (o->control && !c->busy && c->batch < o->control->count)
            c->allowed = o->control->batch[c->batch++];
        while (!*o->stop && (!r->failed || o->keep_going)) {
            unsigned lane;
            if (!o->control && pending_exit(c))
                break;
            for (lane = 0; lane < g->workers && (c->busy & BIT(lane)); ++lane)
                ;
            if (lane == g->workers)
                break;
            i = ready(c);
            if (i == BUILD_SLOTS)
                break;
            admit(c, lane, i);
        }
        if (!c->busy)
            break;
        pump(c, 1);
        observe(c);
        if (!o->control && c->owned)
            pump(c, 0);
    }
    if (*o->stop)
        r->status = RUN_INTERRUPT;
    for (i = 0; i < g->count; ++i) {
        if (!((r->done | r->failed) & BIT(i))) {
            r->state[i] = NOT_RUN;
            r->step[i].reason.kind = WHY_BLOCKED;
            r->step[i].status = RUN_BLOCKED;
            r->step[i].error = FS_OK;
            if (c->waiting & BIT(i))
                record(c, EV_BLOCK, i, BUILD_SLOTS, 0);
        }
    }
}

/* Keep the global error and the S6 step details. Account for every
   representative even when the writer cannot start the first visit. */
static void no_visits(Coordinator *c)
{
    unsigned i;
    LiveRun *r = c->run;
    r->storage = FIXED_BYTES;
    r->first_failure = BUILD_SLOTS;
    block_all(c->g, r);
    for (i = 0; i < c->g->count; ++i) {
        r->state[i] = NOT_RUN;
        if (c->g->keys & BIT(i))
            record(c, EV_BLOCK, i, BUILD_SLOTS, 0);
    }
}

static void run_files(BuildTree *tree, const BuildGraph *g, const RunOptions *o,
                      LiveRun *run, const FsCode *recovery)
{
    Coordinator c = {0};
    BuildIssue issue;
    size_t bound;
    memset(run, 0, sizeof(*run));
    if (!runner_bound(g, &bound) || !checked_order(g, o->control)) {
        run->status = RUN_BLOCKED;
        return;
    }
    c.tree = tree;
    c.g = g;
    c.options = o;
    c.run = run;
    if (*o->stop) {
        run->storage = FIXED_BYTES;
        run->first_failure = BUILD_SLOTS;
        schedule(&c);
        return;
    }
    run->error = recovery ? *recovery : cache_recover(tree);
    if (run->error != FS_OK) {
        run->status = RUN_CACHE;
        run->prediction.blocked = g->keys;
        no_visits(&c);
        return;
    }
    /* Freeze all known lookups on one snapshot. A previous visit can
       repair content shared by another, independent key. */
    predict_files(tree, g, o, run);
    if (run->status != RUN_OK) {
        no_visits(&c);
        return;
    }
    run->first_failure = BUILD_SLOTS;
    if (!runner_total(FIXED_BYTES, sizeof(Worker), g->workers, &run->storage) ||
        run->storage > bound - RUN_STACK || !(c.lane = calloc(g->workers, sizeof(Worker)))) {
        run->status = RUN_FILE;
        run->error = FS_IO;
        no_visits(&c);
        return;
    }
    fs_watch(progress, &c);
    schedule(&c);
    fs_watch(NULL, NULL);
    if (run->status == RUN_OK &&
        build_schedule(g, run->visits, &run->trace, &issue) != BUILD_OK)
        run->status = RUN_BLOCKED;
    free(c.lane);
}

void execute_files(BuildTree *tree, const BuildGraph *g, const RunOptions *o, LiveRun *run)
{
    run_files(tree, g, o, run, NULL);
}

#ifndef KILN_NATIVE
void execute_recovered(BuildTree *tree, const BuildGraph *g, const RunOptions *o,
                       LiveRun *run, FsCode recovery)
{
    run_files(tree, g, o, run, &recovery);
}
#endif

/* A named spawn observes ProcResult directly. It has no publication
   authority. In particular, it cannot install a result on exit zero. */
ActionStatus probe_tool(BuildTree *tree, const BuildRule *rule,
                        volatile sig_atomic_t *stop, LiveStep *s)
{
    ActionJob job;
    FsCode cleanup;
    ActionStatus status = snapshot(tree, rule, NULL, NULL, s);
    if (status == RUN_OK) {
        RunOptions options = {0};
        options.stop = stop;
        status = stage_launch(tree, &job, 0, rule, &s->row, &options);
        s->error = job.error;
        if (status == RUN_OK) {
            proc_finish(&job.proc, stop);
            s->result = job.proc.result;
            s->starts = job.proc.started;
            if (job.proc.interrupted)
                status = RUN_INTERRUPT;
        }
        cleanup = stage_close(tree, &job);
        if (cleanup != FS_OK && status == RUN_OK) {
            s->error = cleanup;
            status = RUN_FILE;
        }
    }
    if (status != RUN_OK && status != RUN_INTERRUPT) {
        s->result.tag = PROC_FAULT;
        s->result.detail = s->error == FS_OK ? FS_PERMISSION :
                           s->error == FS_OVER ? FS_IO : s->error;
    }
    return status;
}
