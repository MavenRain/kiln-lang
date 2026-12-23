/* Start from a checked plan. Use the same choices for the file run,
   two model orders, a clean run and the proof. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#define main kiln_main
#include "../src/main.c"
#undef main
#include "../src/air_internal.h"
#include "domain.h"
#include "observe.h"
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>

typedef struct {
    int fd;
    char path[sizeof(workspace)];
    ModelStore prior;
    unsigned count;
    ActionRecord row[9];
    AirEntry entry[9];
} History;
typedef struct {
    const char *name, *program, *bytes[6];
    unsigned executed, will, may, hit, prior;
    AirMode mode;
} Case;

static const Case cases[] = {
    {"diamond", "build/test-tool", {"A","B#old","A","AB","A","ABA"}, 15,1,14,0,0,AIR_BYTES},
    {"cutoff", "build/test-tool", {"A","B#new","A","AB","A","ABA"}, 2,2,8,5,4,AIR_BYTES},
    {"warm", "build/test-tool", {"A","B#new","A","AB","A","ABA"}, 0,0,0,15,5,AIR_DIGEST},
    {"tool", "build/test-tool2", {"A","B#new","A","AB","A","ABA"}, 15,1,14,0,5,AIR_BYTES},
    {"contents", "build/test-tool", {"ZY","C#","ZY","ZYC","ZY","ZYCZY"}, 15,1,14,0,0,AIR_BYTES}
};

static AirWitness witness;
static AirStatement claim;
static AirReceipt receipt;
static ModelInput input;
static LiveRun dry, real, clean;
static History left, right, other;
static volatile sig_atomic_t stop;
static unsigned cuts, live_starts, clean_starts;
static int here;

static void new_history(const char *base, History *h)
{
    *h = (History){0};
    h->fd = test_tree(base);
    strcpy(h->path, workspace);
}

static void fixture(int root, const char *src, const char *dst, const Digest *d)
{
    char buf[8192];
    unsigned n;
    NEED(fs_read(here, src, buf, sizeof(buf)-1, &n) == FS_OK);
    buf[n] = 0;
    if (d) {
        char *p = strstr(buf, "0123456789abcdef");
        NEED(p && p[64] == '"');
        memcpy(p, d->hex, 64);
    }
    NEED(fs_store(root, dst, buf, n) == FS_OK);
}

static Digest install(History *h, const Case *c)
{
    Digest d = copy_tool(h->fd, c->program, "/tools/cc");
    put_bytes(h->fd, "source/src/seed.c", c->bytes[0], strlen(c->bytes[0]));
    put_bytes(h->fd, "source/src/comment.c", c->bytes[1], strlen(c->bytes[1]));
    return d;
}

static void check_graph(History *h, Digest d)
{
    File f = {0};
    PlanRequest q = {0};
    char path[sizeof(workspace)+32];
    char *buf = malloc(MAX_BYTES+1), *text = malloc(MAX_BYTES);
    size_t n;
    unsigned i;
    fixture(h->fd, "test/s5/Model.kiln", "s5/Model.kiln", &d);
    fixture(h->fd, "test/s9/Diamond.kiln", "s9/Diamond.kiln", NULL);
    snprintf(path, sizeof(path), "%s/s9/Diamond.kiln", h->path);
    q.target = "steps";
    q.circuit = 1;
    f.plan = &q;
    f.arena = calloc(MAX_SLOTS, sizeof(Slot));
    NEED(f.arena && buf && text && read_source(&f, path, buf) && parse(&f));
    NEED(print_file(&f, text, &n) && f.external);
    check_project(&f, path, ":memory:");
    NEED(!f.error.code && f.parsed == 7 && f.typed == 7 && f.laws == 1);
    NEED(f.tests == 1 && f.circuit_rows == 2048 && q.found);
    NEED(q.steps.count == 3 && q.graph.count == 4 && q.graph.workers == 2);
    for (i = 0; i < 4; ++i)
        NEED(!strcmp(q.graph.rule[i].cmd.tool.digest.hex, d.hex));
    witness.graph = q.graph;
    free(f.arena);
    free(buf);
    free(text);
}

static void choices(const Case *c)
{
    unsigned i;
    input = (ModelInput){0};
    input.count = 2;
    input.source[0].loc = path_of("src/seed.c", 1);
    input.source[1].loc = path_of("src/comment.c", 1);
    for (i = 0; i < 6; ++i) {
        ModelFile *m;
        AirFile *f = &witness.file[i];
        unsigned n = strlen(c->bytes[i]);
        if (i < 2)
            m = &input.source[i];
        else {
            ModelOutcome *o = &input.outcome[i-2];
            o->count = 1;
            m = &o->writes[0];
            m->loc = witness.graph.rule[i-2].outputs[0];
        }
        sha3_256(m->digest.hex, c->bytes[i], n);
        if (c->mode == AIR_DIGEST) {
            ZkDigest h;
            NEED(air_from_hex(&m->digest, &h));
            f->n = 32;
            memcpy(f->bytes, h.bytes, 32);
        } else {
            NEED(n <= AIR_FILE_MAX);
            f->n = n;
            memcpy(f->bytes, c->bytes[i], n);
        }
    }
}

static void compare_cache(const History *h, BuildTree *tree)
{
    unsigned i;
    int fd;
    DIR *d;
    struct dirent *ent;
    unsigned count = 0;
    if (!h->count) {
        NEED(tree->state < 0);
        return;
    }
    fd = openat(tree->state, "actions", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    NEED(fd >= 0 && (d = fdopendir(fd)));
    while ((ent = readdir(d))) {
        if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, ".."))
            continue;
        for (i = 0; i < h->count; ++i)
            if (!strcmp(h->row[i].key.hex, ent->d_name))
                break;
        NEED(i < h->count);
        ++count;
    }
    NEED(!closedir(d) && count == h->count);
    for (i = 0; i < h->count; ++i) {
        ActionRecord found;
        NEED(cache_find(tree, &h->row[i], &found) == 1 && found.count == 1);
        NEED(!strcmp(found.key.hex, h->row[i].key.hex));
        NEED(!strcmp(found.snapshot.hex, h->row[i].snapshot.hex));
        NEED(!strcmp(found.outputs[0].digest.hex, h->row[i].outputs[0].digest.hex));
    }
}

static void trial(History *h, const Case *c, LiveRun *r, int fresh_run)
{
    const BuildGraph *g = &witness.graph;
    RunOptions o = {0,0,&stop};
    ModelResult fixed, actual;
    BuildTree t;
    Prediction p;
    size_t bound;
    unsigned i, mask = fresh_run ? 15 : c->executed;
    input.prior = h->prior;
    NEED(tree_open(&t, h->path, TREE_QUERY) == FS_OK);
    compare_cache(h, &t);
    predict_files(&t, g, &o, &dry);
    NEED(!dry.executed && !dry.starts && !dry.count);
    tree_close(&t);
    NEED(model_predict(g, &input, &p) && !p.blocked);
    NEED(p.will == (fresh_run ? 1 : c->will) && p.may == (fresh_run ? 14 : c->may));
    NEED(p.hit == (fresh_run ? 0 : c->hit));
    NEED(!memcmp(&p, &dry.prediction, sizeof(p)));
    NEED(model_run(g, &input, "+0-0+1-1+2-2+3-3", &fixed));
    NEED(!fixed.failed && fixed.executed == mask && fixed.hits == (15 ^ mask));
    NEED(tree_open(&t, h->path, TREE_BUILD) == FS_OK);
    execute_files(&t, g, &o, r);
    tree_close(&t);
    NEED(r->status == RUN_OK && r->executed == mask && r->starts == population(mask));
    NEED(!memcmp(&p, &r->prediction, sizeof(p)));
    bounds(g, &p, r);
    cuts += audit_events(g, r);
    NEED(runner_bound(g, &bound) && r->storage + RUN_STACK <= bound);
    NEED(model_run(g, &input, r->visits, &actual));
    NEED(!actual.failed && actual.executed == mask && actual.hits == r->hits);
    NEED(model_equal(&fixed.store, &actual.store));
    NEED(!memcmp(&actual.trace, &fixed.trace, sizeof(Summary)));
    NEED(!memcmp(&r->trace.trace, &fixed.trace, sizeof(Summary)));
    for (i = 0; i < 4; ++i) {
        const ActionRecord *a = &r->step[i].row;
        const ModelEntry *b = &actual.store.entry[i];
        NEED(b->present && b->count == 1 && a->count == 1);
        NEED(!strcmp(a->key.hex, b->key.hex) && !strcmp(a->command.hex, b->command.hex));
        NEED(!strcmp(a->outputs[0].digest.hex, b->outputs[0].digest.hex));
        NEED(!strcmp(b->outputs[0].digest.hex, input.outcome[i].writes[0].digest.hex));
    }
    h->prior = actual.store;
}

static void bind_run(History *h, const Case *c)
{
    static ZkDigest plan_opening, empty_opening;
    static unsigned char cold[AIR_PUBLIC_CAP];
    unsigned char wire[AIR_PUBLIC_CAP];
    size_t size;
    BuildTree tree;
    AirOptions o = {0};
    unsigned i;
    int random = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    NEED(random >= 0 && read(random, witness.blind, 128) == 128 && !close(random));
    if (c == cases) {
        plan_opening = witness.blind[0];
        empty_opening = witness.blind[2];
    }
    if (c != cases+3)
        witness.blind[0] = plan_opening;
    if (!c->prior)
        witness.blind[2] = empty_opening;
    NEED(h->count == c->prior && h->count <= AIR_CACHE_SLOTS);
    memcpy(witness.cache, h->entry, h->count*sizeof(AirEntry));
    strcpy(witness.visits, real.visits);
    o.mode = c->mode;
    for (i = 0; i < 4; ++i)
        o.step[i].decision = real.hits & BIT(i) ? AIR_HIT : AIR_RUN;
    NEED(air_commit(&witness, &o, &claim, &receipt) == AIR_OK);
    NEED(air_encode(&claim, wire, sizeof(wire), &size) == AIR_OK && size == 979);
    if (c == cases)
        memcpy(cold, wire, size);
    if (c == cases+4) {
        NEED(!memcmp(wire, cold, size-96));
        NEED(memcmp(wire+size-96, cold+size-96, 32));
        NEED(!memcmp(wire+size-64, cold+size-64, 32));
        NEED(memcmp(wire+size-32, cold+size-32, 32));
    }
    for (i = 0; i < 4; ++i) {
        const ActionRecord *r = &real.step[i].row;
        Digest k, s, d;
        unsigned j;
        air_hex(receipt.key[i], &k);
        air_hex(receipt.snapshot[i], &s);
        air_hex(receipt.command[i], &d);
        NEED(!strcmp(r->key.hex, k.hex) && !strcmp(r->snapshot.hex, s.hex));
        NEED(!strcmp(r->command.hex, d.hex));
        for (j = 0; j < c->prior; ++j)
            if (!strcmp(h->row[j].key.hex, k.hex))
                break;
        if (real.hits & BIT(i)) {
            NEED(j < c->prior);
            NEED(!memcmp(&receipt.binding[i], &h->entry[j].binding, 32));
        } else {
            NEED(j == c->prior && h->count < 9);
            h->row[h->count] = *r;
            h->entry[h->count++] = (AirEntry){1,receipt.snapshot[i],receipt.binding[i]};
        }
    }
    NEED(tree_open(&tree, h->path, TREE_QUERY) == FS_OK);
    compare_cache(h, &tree);
    tree_close(&tree);
}

static double now_seconds(void)
{
    struct timespec ts;
    NEED(!clock_gettime(CLOCK_MONOTONIC, &ts));
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static void make_proof(const Case *c, int home)
{
    AirInitial first;
    AirWork w;
    AirProof proof;
    AirShape shape;
    Digest root;
    size_t n;
    double start, elapsed;
    unsigned char *data;
    AirError e;
    NEED(air_shape(&claim, &shape) == AIR_OK && shape.used == 1127);
    NEED(shape.m == 2048 && shape.n == 32768 && shape.rounds == 12 && shape.h == 15);
    start = now_seconds();
    e = air_prove(&claim, &witness, &first, &proof, &w);
    elapsed = now_seconds() - start;
    if (e)
        fprintf(stderr, "proof %s: %s\n", c->name, air_error(e));
    NEED(e == AIR_OK && proof.n == 7227856 && shape.bytes == proof.n);
    NEED(w.checks == 16384 && w.identities == 16384*6217 && w.transforms == 7744);
    NEED(w.leaves == 131056 && w.openings == 2048 && w.folds == 32760);
    NEED(w.trace.inversions == 484);
    NEED(w.trace.file_cells == (c->mode == AIR_BYTES ? 816 : 0));
    NEED(w.trace.rounds == (c->mode == AIR_BYTES ? 984 : 840));
    printf("s9 trace %s inversions %llu file cells %llu rounds %llu\n", c->name,
           (unsigned long long)w.trace.inversions, (unsigned long long)w.trace.file_cells,
           (unsigned long long)w.trace.rounds);
    data = malloc(4+979+proof.n);
    NEED(data && air_encode(&claim, data+4, 979, &n) == AIR_OK && n == 979);
    zk_word(data, n);
    memcpy(data+4+n, proof.data, proof.n);
    put_bytes(home, "public", data, 4+n+proof.n);
    air_hex(first.digest, &root);
    put_bytes(home, "root", root.hex, 64);
    printf("s9 proof %s used %u rows %u bytes %zu transforms %llu checks %llu "
           "identities %llu leaves %llu folds %llu openings %llu entropy %zu seconds %.3f\n",
           c->name, shape.used, shape.m, proof.n, (unsigned long long)w.transforms,
           (unsigned long long)w.checks, (unsigned long long)w.identities,
           (unsigned long long)w.leaves, (unsigned long long)w.folds,
           (unsigned long long)w.openings, w.entropy, elapsed);
    free(data);
    free(proof.data);
    fflush(stdout);
}

static void public_only(int home)
{
    char root[65];
    char *args[] = {"build/air-verify",root,NULL}, *env[] = {NULL};
    int r = openat(home, "root", O_RDONLY);
    int x = openat(home, "public", O_RDONLY);
    int y = openat(home, "reply", O_WRONLY | O_CREAT | O_EXCL, 0600);
    int z = openat(home, "errors", O_WRONLY | O_CREAT | O_EXCL, 0600);
    NEED(r >= 0 && read(r, root, 65) == 64 && !close(r));
    root[64] = 0;
    NEED(x >= 0 && y >= 0 && z >= 0);
    NEED(dup2(x, 0) == 0 && dup2(y, 1) == 1 && dup2(z, 2) == 2);
    NEED(!close(x) && !close(y) && !close(z));
    execve(args[0], args, env);
    _exit(127);
}

static void certify(const Case *c, const char *base)
{
    int home = test_tree(base);
    unsigned verify;
    printf("s9 public %s %s\n", c->name, workspace);
    fflush(stdout);
    for (verify = 0; verify <= 1; ++verify) {
        int status;
        struct rusage use;
        double start = now_seconds();
        pid_t pid = fork();
        NEED(pid >= 0);
        if (!pid) {
            if (verify)
                public_only(home);
            make_proof(c, home);
            _exit(0);
        }
        NEED(wait4(pid, &status, 0, &use) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
        printf("s9 %s %s seconds %.3f maxrss %ld\n", verify ? "verify" : "prove",
               c->name, now_seconds()-start, (long)use.ru_maxrss);
        fflush(stdout);
    }
    exact_file(home, "reply", "ok\n", 3);
    exact_file(home, "errors", "", 0);
    NEED(!close(home));
}

int main(int argc, char **argv)
{
    unsigned i;
    int trace_only = argc == 3 && !strcmp(argv[2], "trace");
    NEED(argc == 2 || trace_only);
    here = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    NEED(here >= 0);
    new_history(argv[1], &left);
    new_history(argv[1], &other);
    for (i = 0; i < 5; ++i) {
        const Case *c = &cases[i];
        History *h = i == 4 ? &other : &left;
        Digest d, copy;
        witness = (AirWitness){0};
        printf("s9 case %s tree %s\n", c->name, h->path);
        fflush(stdout);
        d = install(h, c);
        check_graph(h, d);
        choices(c);
        trial(h, c, &real, 0);
        new_history(argv[1], &right);
        copy = install(&right, c);
        NEED(!strcmp(copy.hex, d.hex));
        trial(&right, c, &clean, 1);
        NEED(model_equal(&h->prior, &right.prior));
        same_outputs(h->fd, right.fd, &witness.graph, &real, &clean);
        NEED(!memcmp(&real.trace.trace, &clean.trace.trace, sizeof(Summary)));
        NEED(!close(right.fd));
        bind_run(h, c);
        live_starts += real.starts;
        clean_starts += clean.starts;
        printf("s9 %s before %u executed %u hits %u visits %s clean %s\n",
               c->name, c->prior, real.executed, real.hits, real.visits, clean.visits);
        fflush(stdout);
        if (!trace_only)
            certify(c, argv[1]);
    }
    NEED(live_starts == 13 && clean_starts == 20 && cuts == 189);
    NEED(!close(left.fd) && !close(other.fd) && !close(here));
    puts("s9 choices: ok (10 predictions, 20 models, 5 clean comparisons, 13+20 starts, 189 cuts)");
    return 0;
}
