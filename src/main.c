#define _GNU_SOURCE
#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#include "database.h"
#include "runtime.h"
#include "air.h"
#include "native_text.h"

#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define VERSION "kiln-lang 0.0.0 (S0 stub)"

typedef enum { CHECK, FORMAT, CHECK_FORMAT, CHECK_PROOF } Mode;

static int usage(void)
{
    fputs("usage: langc --version | langc fmt [--check] FILE | langc [--db DB] "
          "check --json FILE | plan FILE TARGET | add FILE | update FILE | rename NAME NEW | "
          "export DIR | query FORM KEY\n", stderr);
    return 2;
}

static void json(const File *file)
{
    const Diagnostic *d = &file->error;
    printf("{\"schema\":\"kiln-check-v1\",\"ok\":%s,"
           "\"counts\":{\"parsed\":%u,\"typed\":%u,\"laws_discharged\":%u,"
           "\"tests_passed\":%u,\"circuit_rows\":%u},\"diagnostics\":[",
           d->code ? "false" : "true", file->parsed, file->typed, file->laws,
           file->tests, file->circuit_rows);
    diagnostic_json(d);
    puts("]}");
}

static int report(const File *file, Mode mode)
{
    const Diagnostic *d = &file->error;
    if (mode == CHECK || mode == CHECK_PROOF)
        json(file);
    if (!d->code)
        return 0;
    fprintf(stderr, "langc: %s: %u:%u: %s; %s\n",
            d->code, d->at.line, d->at.col, d->message, d->hint);
    return !strcmp(d->code, "IO") ? 2 : 1;
}

int read_source(File *file, const char *path, char *source)
{
    file->source.data = source;
    if (!read_regular(path, source, &file->source.len))
        return refuse(file, (Position){0, 0}, "IO", "cannot read the file",
                      "give the path of a readable file");
    if (file->source.len > MAX_BYTES)
        return refuse(file, (Position){1, 1}, "LIMIT_SIZE", "file exceeds 1048576 bytes",
                      "split the file into smaller files");
    return 1;
}

/* The plan table of a native runner (docs/NATIVE.md, section 4). It has no
   derived field: the runner calls build_graph. */
typedef struct {
    unsigned char *out;
    size_t cap, used;
    int full;
} TableWriter;

static void table_bytes(TableWriter *w, const void *data, size_t n)
{
    w->full |= n > w->cap - w->used;
    if (n && !w->full) {
        memcpy(w->out + w->used, data, n);
        w->used += n;
    }
}

static void table_word(TableWriter *w, unsigned long value)
{
    unsigned char b[4];
    b[0] = value & 255;
    b[1] = value >> 8 & 255;
    b[2] = value >> 16 & 255;
    b[3] = value >> 24 & 255;
    table_bytes(w, b, sizeof(b));
}

static void table_text(TableWriter *w, const char *text)
{
    size_t n = strlen(text);
    table_word(w, n);
    table_bytes(w, text, n);
}

static void table_place(TableWriter *w, const Location *loc)
{
    table_text(w, loc->path);
    table_word(w, loc->source);
}

static void table_command(TableWriter *w, const BuildCmd *c)
{
    unsigned i;
    table_text(w, c->tool.path);
    table_text(w, c->tool.digest.hex);
    table_word(w, c->tool.deterministic);
    table_place(w, &c->cwd);
    table_word(w, c->seconds);
    table_word(w, c->stdout_cap);
    table_word(w, c->stderr_cap);
    table_word(w, c->envc);
    for (i = 0; i < c->envc; ++i) {
        table_text(w, c->env[i].name);
        table_text(w, c->env[i].value);
    }
    table_word(w, c->argc);
    for (i = 0; i < c->argc; ++i) {
        table_word(w, c->args[i].kind);
        table_place(w, &c->args[i].loc);
    }
}

/* Give the size of the table, or 0 if it is over cap. Read only the target,
   the graph and name[i]: `names` can dangle after a project check. */
static size_t plan_table(const PlanRequest *p, unsigned char *out, size_t cap)
{
    const BuildGraph *g = &p->graph;
    TableWriter w = {0};
    unsigned i, j;
    w.out = out;
    w.cap = cap;
    table_bytes(&w, "KILNPLAN", 8);
    table_word(&w, 1);
    table_text(&w, p->target);
    table_word(&w, g->count);
    table_word(&w, g->capacity);
    table_word(&w, g->workers);
    table_word(&w, g->worker_cap);
    for (i = 0; i < g->count; ++i) {
        const BuildRule *r = &g->rule[i];
        table_text(&w, p->name[i]);
        table_command(&w, &r->cmd);
        table_word(&w, r->count);
        for (j = 0; j < r->count; ++j)
            table_place(&w, &r->outputs[j]);
    }
    return w.full ? 0 : w.used;
}

/* The formats of docs/EXPORT.md. The order is that of its table. */
typedef enum {
    EXPORT_NONE, EXPORT_NINJA, EXPORT_MAKE, EXPORT_NIX, EXPORT_GRAPH, EXPORT_COMPDB
} ExportForm;

/* langc build. Only build_command sets the pointer `native`, so run and
   process keep their parameters. */
typedef struct {
    const char *out, *compiler;
    int c99;
    ExportForm form;
    volatile sig_atomic_t *stop;
} Native;

static const Native *native;

typedef enum { NATIVE_OK, NATIVE_START, NATIVE_WRITE, NATIVE_EXIT } NativeFault;

enum {
    NATIVE_ROW = 12,
    NATIVE_TABLE = 65536, /* more than a full graph, without the target */
    NATIVE_NAP = 2000000, /* nanoseconds */
    NATIVE_TRIES = 100
};

/* The work directory and the paths in it. `sub` ends with a slash. */
typedef struct { char *dir, *source, *sub, *made; } NativeWork;

static void native_nap(void)
{
    struct timespec t;
    t.tv_sec = 0;
    t.tv_nsec = NATIVE_NAP;
    nanosleep(&t, NULL);
}

/* The first n bytes of a, then b. */
static char *native_join(const char *a, size_t n, const char *b)
{
    size_t m = strlen(b) + 1;
    char *s = malloc(n + m);
    if (s) {
        memcpy(s, a, n);
        memcpy(s + n, b, m);
    }
    return s;
}

/* NAME in the first n bytes of DIR. An empty or relative DIR counts from
   the start directory, which can be unknown (NULL). */
static char *native_path(const char *start, const char *dir, size_t n, const char *name)
{
    int fixed = n && *dir == '/';
    const char *base = fixed ? "" : start;
    size_t size = base ? strlen(base) + n + strlen(name) + 3 : 0;
    char *path = size ? malloc(size) : NULL;
    if (path)
        snprintf(path, size, "%s%s%.*s%s%s", base, fixed ? "" : "/", (int)n, dir,
                 n ? "/" : "", name);
    return path;
}

/* Keep the path of a regular file that this user can execute. */
static char *native_program(char *path)
{
    struct stat st;
    if (path && !stat(path, &st) && S_ISREG(st.st_mode) && !access(path, X_OK))
        return path;
    free(path);
    return NULL;
}

static char *native_compiler(const char *name)
{
    char *start = getcwd(NULL, 0), *path = NULL;
    const char *list = strchr(name, '/') ? NULL : getenv("PATH");
    if (*name == '/')
        path = native_program(native_join(name, strlen(name), ""));
    else if (strchr(name, '/'))
        path = native_program(native_path(start, "", 0, name));
    while (list && !path) {
        size_t n = strcspn(list, ":");
        path = native_program(native_path(start, list, n, name));
        list = list[n] ? list + n + 1 : NULL;
    }
    free(start);
    return path;
}

static int native_write(int fd, const void *data, size_t n)
{
    const char *p = data;
    while (n) {
        ssize_t got = write(fd, p, n);
        if (!got || (got < 0 && errno != EINTR))
            return 0;
        if (got > 0) {
            p += got;
            n -= (size_t)got;
        }
    }
    return 1;
}

static int native_rows(int fd, const unsigned char *table, size_t n)
{
    char row[4 * NATIVE_ROW + 2];
    size_t i, used = 0;
    int ok = 1;
    for (i = 0; ok && i < n; ++i) {
        used += (size_t)snprintf(row + used, sizeof(row) - used, "%u,", (unsigned)table[i]);
        if (i % NATIVE_ROW == NATIVE_ROW - 1 || i + 1 == n) {
            row[used++] = '\n';
            ok = native_write(fd, row, used);
            used = 0;
        }
    }
    return ok;
}

static int native_unit(int fd, const unsigned char *table, size_t n)
{
    static const char end[] =
        "};\n"
        "int main(int argc, char **argv)\n"
        "{\n"
        "    return native_main(argc, argv, kiln_plan, sizeof(kiln_plan));\n"
        "}\n";
    char head[80];
    unsigned part;
    int ok = 1;
    for (part = 0; ok && part < KILN_TEXT_PARTS; ++part)
        ok = native_write(fd, kiln_text[part], kiln_text_size[part]);
    snprintf(head, sizeof(head), "static const unsigned char kiln_plan[%lu] = {\n",
             (unsigned long)n);
    return ok && native_write(fd, head, strlen(head)) && native_rows(fd, table, n) &&
           native_write(fd, end, sizeof(end) - 1);
}

static int native_sync(int fd)
{
    int bad;
    do
        bad = fsync(fd);
    while (bad && errno == EINTR);
    return !bad;
}

static int native_create(const char *path)
{
    int fd;
    do
        fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    while (fd < 0 && errno == EINTR);
    return fd;
}

/* `ok` is the result of the writes. After EINTR the descriptor can be
   closed already. */
static int native_finish(int fd, int ok)
{
    ok = ok && native_sync(fd);
    return (!close(fd) || errno == EINTR) && ok;
}

static int native_source(const char *path, const PlanRequest *p)
{
    size_t cap = NATIVE_TABLE + strlen(p->target);
    unsigned char *table = malloc(cap);
    size_t n = table ? plan_table(p, table, cap) : 0;
    int fd = n ? native_create(path) : -1;
    int ok = fd >= 0 && native_finish(fd, native_unit(fd, table, n));
    free(table);
    return ok;
}

/* Make the work directory next to OUT, so that the rename stays in one
   file system. */
static int native_space(NativeWork *w, const char *out)
{
    const char *slash = strrchr(out, '/'), *base = slash ? slash + 1 : out;
    char *dir;
    size_t n;
    if (!*base || !strcmp(base, ".") || !strcmp(base, ".."))
        return 0;
    dir = native_join(out, (size_t)(base - out), ".kiln-XXXXXX");
    if (!dir || !mkdtemp(dir)) {
        free(dir);
        return 0;
    }
    n = strlen(dir);
    w->dir = dir;
    w->source = native_join(dir, n, "/kiln-native.c");
    w->sub = native_join(dir, n, "/out/");
    w->made = w->sub ? native_join(w->sub, strlen(w->sub), base) : NULL;
    return w->source && w->made && !mkdir(w->sub, 0777);
}

static int native_remove(const char *path, const struct stat *st, int kind, struct FTW *at)
{
    (void)st;
    (void)kind;
    (void)at;
    return remove(path) && errno != ENOENT;
}

/* A killed compiler can leave a process that ends a little later, so a
   directory that is not empty gets another try. */
static void native_clear(const NativeWork *w)
{
    int i;
    for (i = 0; w->dir && i < NATIVE_TRIES &&
                nftw(w->dir, native_remove, 16, FTW_DEPTH | FTW_PHYS); ++i)
        native_nap();
    free(w->dir);
    free(w->source);
    free(w->sub);
    free(w->made);
}

static int native_default(int sig)
{
    struct sigaction normal = {0};
    normal.sa_handler = SIG_DFL;
    sigemptyset(&normal.sa_mask);
    return !sigaction(sig, &normal, NULL);
}

/* The child has its own process group, so that a stop also ends the
   programs that the compiler started. */
static void native_child(const char *compiler, const NativeWork *w, int fault)
{
    char *argv[8];
    int null = open("/dev/null", O_RDONLY), e;
    argv[0] = (char *)compiler;
    argv[1] = "-std=c99";
    argv[2] = "-Wall";
    argv[3] = "-Werror";
    argv[4] = "kiln-native.c";
    argv[5] = "-o";
    argv[6] = w->made + strlen(w->dir) + 1;
    argv[7] = NULL;
    if (null >= 0 && !setpgid(0, 0) && native_default(SIGINT) && dup2(null, 0) >= 0 &&
        dup2(2, 1) >= 0 && !chdir(w->dir)) {
        if (null > 2)
            close(null);
        execv(compiler, argv);
    }
    e = errno;
    native_write(fault, &e, sizeof(e));
    _exit(127);
}

/* A descriptor below 3 would be lost in the child. */
static int native_high(int fd)
{
    int high = fd;
    if (fd >= 0 && fd < 3) {
        high = fcntl(fd, F_DUPFD, 3);
        close(fd);
    }
    return high;
}

/* The end of the pipe without a byte shows that exec closed it. */
static int native_started(int fd)
{
    ssize_t n;
    int e;
    do
        n = read(fd, &e, sizeof(e));
    while (n < 0 && errno == EINTR);
    return !n;
}

/* Poll with a short sleep. With a blocking wait, a signal between the test
   of the flag and the wait would be lost. */
static int native_wait(pid_t pid, volatile sig_atomic_t *stop)
{
    int status = 0, killed = 0;
    pid_t got = 0;
    while (got != pid && (got >= 0 || errno == EINTR)) {
        if (*stop && !killed) {
            kill(-pid, SIGKILL);
            kill(pid, SIGKILL);
            killed = 1;
        }
        got = waitpid(pid, &status, WNOHANG);
        if (!got)
            native_nap();
    }
    return got == pid && WIFEXITED(status) && !WEXITSTATUS(status);
}

static NativeFault native_compile(const char *compiler, const NativeWork *w,
                                  volatile sig_atomic_t *stop)
{
    int fd[2], started, done;
    pid_t pid = -1;
    if (pipe(fd))
        return NATIVE_START;
    fd[0] = native_high(fd[0]);
    fd[1] = native_high(fd[1]);
    /* An ignored SIGCHLD would lose the exit status. */
    if (fd[0] >= 0 && fd[1] >= 0 && !fcntl(fd[0], F_SETFD, FD_CLOEXEC) &&
        !fcntl(fd[1], F_SETFD, FD_CLOEXEC) && native_default(SIGCHLD))
        pid = fork();
    if (!pid)
        native_child(compiler, w, fd[1]);
    if (fd[1] >= 0)
        close(fd[1]);
    if (pid > 0)
        setpgid(pid, pid);
    started = pid > 0 && native_started(fd[0]);
    if (fd[0] >= 0)
        close(fd[0]);
    done = pid > 0 && native_wait(pid, stop);
    return !started ? NATIVE_START : done ? NATIVE_OK : NATIVE_EXIT;
}

/* All steps before the rename, in the fault order of the contract. */
static NativeFault native_make(const PlanRequest *p, NativeWork *w)
{
    char *compiler = native->c99 ? NULL : native_compiler(native->compiler);
    NativeFault fault = NATIVE_OK;
    if (!native->c99 && !compiler)
        return NATIVE_START;
    if (!native_space(w, native->out) ||
        !native_source(native->c99 ? w->made : w->source, p))
        fault = NATIVE_WRITE;
    else if (compiler)
        fault = native_compile(compiler, w, native->stop);
    free(compiler);
    return fault;
}

static int native_rename(const char *from, const char *to)
{
    int bad;
    do
        bad = rename(from, to);
    while (bad && errno == EINTR);
    return !bad;
}

/* SIGINT is blocked before the last test of the flag and stays blocked
   until the process ends. So a stop gives no reply and no new OUT, or the
   reply is complete. file_end makes the status 130 for a stop. */
static int native_stopped(void)
{
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigprocmask(SIG_BLOCK, &mask, NULL);
    return *native->stop != 0;
}

static int native_build(const PlanRequest *p)
{
    static const char *const code[] = {"", "COMPILER_START", "OUT_WRITE", "COMPILER_EXIT"};
    NativeWork w = {NULL, NULL, NULL, NULL};
    NativeFault fault = native_make(p, &w);
    int stopped = native_stopped();
    if (!stopped && !fault && !native_rename(w.made, native->out))
        fault = NATIVE_WRITE;
    native_clear(&w);
    if (stopped)
        return 1;
    if (fault)
        printf("{\"schema\":\"kiln-native-v1\",\"error\":\"%s\"}\n", code[fault]);
    else
        printf("{\"schema\":\"kiln-native-v1\",\"target\":\"%s\",\"form\":\"%s\"}\n",
               p->target, native->c99 ? "c99" : "runner");
    return fault != NATIVE_OK;
}

/* Exports (docs/EXPORT.md). An export reads the checked plan only: it starts
   no action and no tool. */
enum { EXPORT_BYTES = 262144 }; /* more than a full graph in each format */

static const char *const export_name[] = {"", "ninja", "make", "nix", "graph", "compdb"};

#define IN(form) (1u << EXPORT_##form)
#define LOST_RUN (IN(NINJA) | IN(MAKE) | IN(NIX) | IN(COMPDB))

/* One row for each guarantee that a format loses, in the order of the table. */
static const struct { const char *text; unsigned lost; } export_lost[] = {
    {"declared inputs", IN(COMPDB)},
    {"declared outputs", IN(COMPDB)},
    {"refusal of undeclared writes", LOST_RUN | IN(GRAPH)},
    {"content keys", IN(NINJA) | IN(MAKE) | IN(GRAPH) | IN(COMPDB)},
    {"new run after a changed command", IN(MAKE) | IN(COMPDB)},
    {"early cutoff by content", IN(MAKE) | IN(NIX) | IN(GRAPH) | IN(COMPDB)},
    {"equal actions run one time", IN(COMPDB)},
    {"at most k actions", IN(MAKE) | IN(NIX) | IN(COMPDB)},
    {"stop and keep-going", IN(GRAPH) | IN(COMPDB)},
    {"discovered inputs", IN(COMPDB)},
    {"clean environment", IN(COMPDB)},
    {"program name in argv[0]", LOST_RUN},
    {"digest check of the tool", LOST_RUN},
    {"time limit", LOST_RUN},
    {"limits of the two streams", LOST_RUN},
    {"a failed action publishes nothing", IN(NINJA) | IN(GRAPH) | IN(COMPDB)},
    {"atomic set of outputs", IN(NINJA) | IN(GRAPH) | IN(COMPDB)},
    {"recovery from the journal", LOST_RUN | IN(GRAPH)}
};

/* The actions in rank order, then in slot order. Action aN is slot[N]. */
typedef struct { unsigned count, slot[BUILD_SLOTS], place[BUILD_SLOTS]; } ExportOrder;

static void export_order(const BuildGraph *g, ExportOrder *o)
{
    unsigned rank, i;
    o->count = 0;
    for (rank = 0; rank <= BUILD_SLOTS; ++rank)
        for (i = 0; i < g->count; ++i)
            if (g->keys & (1u << i) && g->rank[i] == rank) {
                o->place[i] = o->count;
                o->slot[o->count++] = i;
            }
}

static void export_put(TableWriter *w, const char *text)
{
    table_bytes(w, text, strlen(text));
}

static void export_number(TableWriter *w, const char *name, unsigned long value)
{
    char text[64];
    snprintf(text, sizeof(text), "\"%s\":%lu", name, value);
    export_put(w, text);
}

/* The checker accepts only printable ASCII in a text. */
static void export_string(TableWriter *w, const char *text)
{
    export_put(w, "\"");
    for (; *text; ++text) {
        if (*text == '"' || *text == '\\')
            export_put(w, "\\");
        table_bytes(w, text, 1);
    }
    export_put(w, "\"");
}

static void export_action(TableWriter *w, unsigned n, unsigned place)
{
    char text[16];
    snprintf(text, sizeof(text), "%s\"a%u\"", n ? "," : "", place);
    export_put(w, text);
}

static void export_place(TableWriter *w, const Location *loc)
{
    export_put(w, loc->source ? "\"role\":\"source\",\"path\":" : "\"role\":\"output\",\"path\":");
    export_string(w, loc->path);
    export_put(w, "}");
}

/* A path in the build tree. A Kiln path has no character that JSON escapes. */
static void export_path(TableWriter *w, const Location *loc)
{
    export_put(w, loc->source ? "\"source/" : "\"output/");
    export_put(w, loc->path);
    export_put(w, "\"");
}

/* Give the argument that is the C source of a compile action, or argc. */
static unsigned export_source(const BuildCmd *c)
{
    unsigned i, flag = 0, reads = 0, at = c->argc;
    for (i = 0; i < c->argc; ++i) {
        const BuildArg *a = &c->args[i];
        size_t n = strlen(a->loc.path);
        flag |= a->kind == ARG_LITERAL && !strcmp(a->loc.path, "-c");
        if (a->kind == ARG_READ && n > 2 && !strcmp(a->loc.path + n - 2, ".c")) {
            ++reads;
            at = i;
        }
    }
    return flag && reads == 1 ? at : c->argc;
}

static void export_arg(TableWriter *w, const BuildArg *a)
{
    static const char *const kind[] = {"literal", "read", "write", "discover", "pack"};
    export_put(w, "{\"kind\":\"");
    export_put(w, kind[a->kind]);
    export_put(w, "\",");
    if (a->kind == ARG_LITERAL) {
        export_put(w, "\"text\":");
        export_string(w, a->loc.path);
        export_put(w, "}");
    } else {
        export_place(w, &a->loc);
    }
}

static void graph_action(TableWriter *w, const BuildGraph *g, const ExportOrder *o, unsigned at)
{
    const BuildRule *r = &g->rule[o->slot[at]];
    const BuildCmd *c = &r->cmd;
    unsigned i, n = 0;
    export_put(w, "{\"name\":");
    export_action(w, 0, at);
    export_put(w, ",");
    export_number(w, "rank", g->rank[o->slot[at]]);
    export_put(w, ",\"needs\":[");
    for (i = 0; i < o->count; ++i)
        if (g->needs[o->slot[at]] & (1u << o->slot[i]))
            export_action(w, n++, i);
    export_put(w, "],\"tool\":");
    export_string(w, c->tool.path);
    export_put(w, ",\"digest\":");
    export_string(w, c->tool.digest.hex);
    export_put(w, ",\"deterministic\":");
    export_put(w, c->tool.deterministic ? "true" : "false");
    export_put(w, ",\"cwd\":{");
    export_place(w, &c->cwd);
    export_put(w, ",");
    export_number(w, "seconds", c->seconds);
    export_put(w, ",");
    export_number(w, "stdout_cap", c->stdout_cap);
    export_put(w, ",");
    export_number(w, "stderr_cap", c->stderr_cap);
    export_put(w, ",\"env\":[");
    for (i = 0; i < c->envc; ++i) {
        export_put(w, i ? ",[" : "[");
        export_string(w, c->env[i].name);
        export_put(w, ",");
        export_string(w, c->env[i].value);
        export_put(w, "]");
    }
    export_put(w, "],\"args\":[");
    for (i = 0; i < c->argc; ++i) {
        export_put(w, i ? "," : "");
        export_arg(w, &c->args[i]);
    }
    export_put(w, "],\"outputs\":[");
    for (i = 0; i < r->count; ++i) {
        export_put(w, i ? ",{" : "{");
        export_place(w, &r->outputs[i]);
    }
    export_put(w, "]}");
}

static void graph_lost(TableWriter *w, ExportForm form)
{
    unsigned i, n = 0;
    export_put(w, "\"");
    export_put(w, export_name[form]);
    export_put(w, "\":[");
    for (i = 0; i < sizeof(export_lost) / sizeof(*export_lost); ++i)
        if (export_lost[i].lost & (1u << form)) {
            export_put(w, n++ ? "," : "");
            export_string(w, export_lost[i].text);
        }
    export_put(w, form == EXPORT_COMPDB ? "]},\n" : "],\n");
}

static void graph_text(TableWriter *w, const BuildGraph *g, const ExportOrder *o)
{
    unsigned i, n = 0;
    export_put(w, "{\"schema\":\"kiln-graph-v1\",\n\"lost\":{\n");
    for (i = EXPORT_NINJA; i <= EXPORT_COMPDB; ++i)
        graph_lost(w, (ExportForm)i);
    export_put(w, "\"capacity\":{");
    export_number(w, "rules", g->capacity);
    export_put(w, ",");
    export_number(w, "workers", g->worker_cap);
    export_put(w, "},");
    export_number(w, "workers", g->workers);
    export_put(w, ",\n\"slots\":[");
    for (i = 0; i < g->count; ++i)
        export_action(w, i, o->place[g->key[i]]);
    export_put(w, "],\n\"unlisted\":[");
    for (i = 0; i < o->count; ++i) {
        const BuildCmd *c = &g->rule[o->slot[i]].cmd;
        if (export_source(c) == c->argc)
            export_action(w, n++, i);
    }
    export_put(w, "],\n\"actions\":[\n");
    for (i = 0; i < o->count; ++i) {
        graph_action(w, g, o, i);
        export_put(w, i + 1 < o->count ? ",\n" : "\n");
    }
    export_put(w, "]}\n");
}

static void compdb_text(TableWriter *w, const BuildGraph *g, const ExportOrder *o)
{
    unsigned i, j, n = 0;
    export_put(w, "[");
    for (i = 0; i < o->count; ++i) {
        const BuildRule *r = &g->rule[o->slot[i]];
        const BuildCmd *c = &r->cmd;
        unsigned source = export_source(c);
        if (source == c->argc)
            continue;
        export_put(w, n++ ? ",\n{\"directory\":\".\",\"file\":" : "\n{\"directory\":\".\",\"file\":");
        export_path(w, &c->args[source].loc);
        export_put(w, ",\"arguments\":[\"bin");
        export_put(w, c->tool.path);
        export_put(w, "\"");
        for (j = 0; j < c->argc; ++j) {
            export_put(w, ",");
            if (c->args[j].kind == ARG_LITERAL)
                export_string(w, c->args[j].loc.path);
            else
                export_path(w, &c->args[j].loc);
        }
        export_put(w, "]");
        if (r->count == 1) {
            export_put(w, ",\"output\":");
            export_path(w, &r->outputs[0]);
        }
        export_put(w, "}");
    }
    export_put(w, n ? "\n]\n" : "]\n");
}

/* The locations of one action, each one time and at its first position. */
typedef struct { unsigned count; const Location *loc[BUILD_ARGS]; } ExportFiles;

static void export_add(ExportFiles *f, const Location *loc)
{
    unsigned i = 0;
    while (i < f->count && !same_location(f->loc[i], loc))
        ++i;
    f->loc[i] = loc;
    f->count += i == f->count;
}

static void export_files(const BuildRule *r, ExportFiles *in, ExportFiles *out)
{
    unsigned i;
    in->count = out->count = 0;
    for (i = 0; i < r->cmd.argc; ++i)
        if (r->cmd.args[i].kind == ARG_READ)
            export_add(in, &r->cmd.args[i].loc);
    for (i = 0; i < r->count; ++i)
        export_add(out, &r->outputs[i]);
}

enum { SHELL_PLACE = BUILD_PATH + 8 }; /* a role, a slash, a path and the end */

/* F of the contract, or DIR(F): the text before the last slash of F. */
static void shell_place(char *text, const Location *loc, int folder)
{
    snprintf(text, SHELL_PLACE, "%s/%s", loc->source ? "source" : "output", loc->path);
    if (folder)
        *strrchr(text, '/') = 0;
}

/* Write a part of the stage command of action aN. In TEXT, S is the stage, F is
   the location and D is DIR(F). The fixed text has no other capital letter. */
static void shell_put(TableWriter *w, const char *text, unsigned at, const Location *loc)
{
    char stage[32], file[SHELL_PLACE], folder[SHELL_PLACE];
    snprintf(stage, sizeof(stage), ".kiln-export/a%u", at);
    shell_place(file, loc, 0);
    shell_place(folder, loc, 1);
    for (; *text; ++text) {
        if (*text == 'S')
            export_put(w, stage);
        else if (*text == 'F')
            export_put(w, file);
        else if (*text == 'D')
            export_put(w, folder);
        else
            table_bytes(w, text, 1);
    }
}

static void shell_each(TableWriter *w, const char *text, unsigned at, const ExportFiles *f)
{
    unsigned i;
    for (i = 0; i < f->count; ++i)
        shell_put(w, text, at, f->loc[i]);
}

/* As shell_each, but only for the first location in each folder. */
static void shell_folders(TableWriter *w, const char *text, unsigned at, const ExportFiles *f)
{
    char folder[SHELL_PLACE], old[SHELL_PLACE];
    unsigned i, j;
    for (i = 0; i < f->count; ++i) {
        int first = 1;
        shell_place(folder, f->loc[i], 1);
        for (j = 0; j < i; ++j) {
            shell_place(old, f->loc[j], 1);
            first &= strcmp(folder, old) != 0;
        }
        if (first)
            shell_put(w, text, at, f->loc[i]);
    }
}

/* One complete word, with quotes if the shell needs them. */
static void shell_word(TableWriter *w, const char *word)
{
    static const char safe[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
                               "0123456789_-./+=:,@%";
    if (*word && !word[strspn(word, safe)]) {
        export_put(w, word);
        return;
    }
    export_put(w, "'");
    for (; *word; ++word) {
        if (*word == '\'')
            export_put(w, "'\\''");
        else
            table_bytes(w, word, 1);
    }
    export_put(w, "'");
}

/* The way from the working folder wd/ROLE/PATH to the stage, then TEXT. */
static void shell_up(TableWriter *w, const Location *cwd, const char *text)
{
    const char *at;
    export_put(w, " ../../../"); /* wd, the role and the last name */
    for (at = cwd->path; *at; ++at)
        if (*at == '/')
            export_put(w, "../");
    export_put(w, text);
}

/* The environment, the tool and the arguments. A Kiln path needs no quotes. In
   Nix the tool is a store file, and the shell has its path in `tool`. */
static void shell_words(TableWriter *w, const BuildCmd *c, int nix)
{
    char text[BUILD_NAME + 1 + BUILD_TEXT + 1], file[SHELL_PLACE];
    unsigned i;
    for (i = 0; i < c->envc; ++i) {
        snprintf(text, sizeof(text), "%s=%s", c->env[i].name, c->env[i].value);
        export_put(w, " ");
        shell_word(w, text);
    }
    if (nix) {
        export_put(w, " \"$tool\"");
    } else {
        shell_up(w, &c->cwd, "../../bin");
        export_put(w, c->tool.path);
    }
    for (i = 0; i < c->argc; ++i) {
        const BuildArg *a = &c->args[i];
        if (a->kind == ARG_LITERAL) {
            export_put(w, " ");
            shell_word(w, a->loc.path);
        } else {
            shell_up(w, &c->cwd, a->kind == ARG_WRITE ? "out/" : "in/");
            shell_place(file, &a->loc, 0);
            export_put(w, file);
        }
    }
}

/* Make the stage folders of action aN. */
static void shell_mkdir(TableWriter *w, const Location *cwd, unsigned at,
                        const ExportFiles *in, const ExportFiles *out)
{
    shell_put(w, "(umask 077 && /bin/mkdir -p S/in S/out S/wd/F", at, cwd);
    shell_folders(w, " S/in/D", at, in);
    shell_folders(w, " S/out/D", at, out);
    export_put(w, ")");
}

/* Start the tool of action aN, then test its outputs in the stage. */
static void shell_run(TableWriter *w, const BuildCmd *c, unsigned at, const ExportFiles *out,
                      int nix)
{
    shell_put(w, " && (cd ./S/wd/F && exec /usr/bin/env -i", at, &c->cwd);
    shell_words(w, c, nix);
    export_put(w, " </dev/null)");
    shell_each(w, " && test -f S/out/F", at, out);
}

/* The stage command of action aN: one line of sh text without its line feed.
   The caller does the escape step of its format. */
static void shell_stage(TableWriter *w, const BuildRule *r, unsigned at, ExportForm form)
{
    const Location *cwd = &r->cmd.cwd;
    ExportFiles in, out;
    unsigned i;
    export_files(r, &in, &out);
    shell_put(w, "/bin/rm -rf S && ", at, cwd);
    shell_mkdir(w, cwd, at, &in, &out);
    shell_each(w, " && /bin/cp F S/in/F && /bin/chmod 0400 S/in/F", at, &in);
    shell_run(w, &r->cmd, at, &out, 0);
    shell_each(w, " && test ! -d F", at, &out);
    export_put(w, " && /bin/mkdir -p");
    shell_folders(w, " D", at, &out);
    /* The tool can give different bytes the same time. Stamp a changed file
       before moving it. Only Make also needs a new time for equal bytes. */
    for (i = 0; i < out.count; ++i) {
        shell_put(w, " && if ! /usr/bin/cmp -s S/out/F F; then "
                     "/usr/bin/touch -r S/in S/out/F && /bin/mv -f S/out/F F; ", at, out.loc[i]);
        if (form == EXPORT_MAKE)
            shell_put(w, "else /usr/bin/touch -r S/in F; ", at, out.loc[i]);
        export_put(w, "fi");
    }
}

/* The command of action aN in Nix. Each action starts in a new empty folder,
   and the shell has the store paths of the inputs and outputs in iM and oM. */
static void shell_nix(TableWriter *w, const BuildRule *r, unsigned at)
{
    ExportFiles in, out;
    char text[80];
    unsigned i;
    export_files(r, &in, &out);
    shell_mkdir(w, &r->cmd.cwd, at, &in, &out);
    for (i = 0; i < in.count; ++i) {
        snprintf(text, sizeof(text), " && /bin/cp \"$i%u\" S/in/F && /bin/chmod 0400 S/in/F", i);
        shell_put(w, text, at, in.loc[i]);
    }
    shell_run(w, &r->cmd, at, &out, 1);
    for (i = 0; i < out.count; ++i) {
        snprintf(text, sizeof(text), " && /bin/cp S/out/F \"$o%u\"", i);
        shell_put(w, text, at, out.loc[i]);
    }
}

/* Write MARK before each character of SET from START to the end. Move the text
   from its end, because the new text goes over the old text. */
static void export_escape(TableWriter *w, size_t start, const char *set, char mark)
{
    size_t i, more = 0;
    for (i = start; i < w->used; ++i)
        more += strchr(set, w->out[i]) != NULL;
    w->full |= more > w->cap - w->used;
    if (w->full)
        return;
    i = w->used;
    w->used += more;
    while (more) {
        --i;
        w->out[i + more] = w->out[i];
        if (strchr(set, w->out[i]))
            w->out[i + --more] = mark;
    }
}

/* The stage command of action aN with `$$` for each `$`. */
static void export_stage(TableWriter *w, const BuildRule *r, unsigned at, ExportForm form)
{
    size_t start = w->used;
    shell_stage(w, r, at, form);
    export_escape(w, start, "$", '$');
}

/* The header of a format with `#` comments. */
static void export_header(TableWriter *w, ExportForm form)
{
    unsigned i;
    export_put(w, "# kiln-export-v1 ");
    export_put(w, export_name[form]);
    export_put(w, "\n");
    for (i = 0; i < sizeof(export_lost) / sizeof(*export_lost); ++i)
        if (export_lost[i].lost & (1u << form)) {
            export_put(w, "# lost: ");
            export_put(w, export_lost[i].text);
            export_put(w, "\n");
        }
}

/* The outputs of each action, in export order. */
static void export_all(TableWriter *w, const BuildGraph *g, const ExportOrder *o)
{
    ExportFiles in, out;
    unsigned i;
    for (i = 0; i < o->count; ++i) {
        export_files(&g->rule[o->slot[i]], &in, &out);
        shell_each(w, " F", i, &out);
    }
}

static void ninja_text(TableWriter *w, const BuildGraph *g, const ExportOrder *o)
{
    ExportFiles in, out;
    char text[64];
    unsigned i;
    export_header(w, EXPORT_NINJA);
    export_put(w, "ninja_required_version = 1.13\nbuilddir = .kiln-export\npool kiln\n");
    snprintf(text, sizeof(text), "  depth = %u\n", g->workers);
    export_put(w, text);
    export_put(w, "rule kiln\n  command = $cmd\n  description = $name\n  pool = kiln\n"
                  "  restat = 1\n");
    for (i = 0; i < o->count; ++i) {
        const BuildRule *r = &g->rule[o->slot[i]];
        export_files(r, &in, &out);
        export_put(w, "build");
        shell_each(w, " F", i, &out);
        export_put(w, ": kiln");
        shell_each(w, " F", i, &in);
        export_put(w, " | bin");
        export_put(w, r->cmd.tool.path);
        snprintf(text, sizeof(text), "\n  name = a%u\n  cmd = ", i);
        export_put(w, text);
        export_stage(w, r, i, EXPORT_NINJA);
        export_put(w, "\n");
    }
    export_put(w, "build all: phony");
    export_all(w, g, o);
    export_put(w, "\ndefault all\n");
}

/* Each action has one output here: export_refusal refuses the others. */
static void make_text(TableWriter *w, const BuildGraph *g, const ExportOrder *o)
{
    ExportFiles in, out;
    unsigned i;
    export_header(w, EXPORT_MAKE);
    export_put(w, ".POSIX:\n.SUFFIXES:\n.PHONY: all\nall:");
    export_all(w, g, o);
    export_put(w, "\n");
    for (i = 0; i < o->count; ++i) {
        const BuildRule *r = &g->rule[o->slot[i]];
        export_files(r, &in, &out);
        shell_each(w, "F:", i, &out);
        shell_each(w, " F", i, &in);
        export_put(w, " bin");
        export_put(w, r->cmd.tool.path);
        export_put(w, "\n\t");
        export_stage(w, r, i, EXPORT_MAKE);
        export_put(w, "\n");
    }
}

/* The inputs of action aN. The checker gives each output location one owner,
   and the owner is an action of the order. */
static void nix_inputs(TableWriter *w, const BuildGraph *g, const ExportOrder *o, unsigned at)
{
    ExportFiles in, out;
    char text[64];
    unsigned i;
    export_files(&g->rule[o->slot[at]], &in, &out);
    for (i = 0; i < in.count; ++i) {
        if (in.loc[i]->source) {
            snprintf(text, sizeof(text), "    i%u = input ./F;\n", i);
        } else {
            unsigned index = 0;
            int owner = build_owner(g, in.loc[i], &index);
            snprintf(text, sizeof(text), "    i%u = a%u.o%u;\n", i, o->place[owner], index);
        }
        shell_put(w, text, at, in.loc[i]);
    }
}

static void nix_text(TableWriter *w, const BuildGraph *g, const ExportOrder *o)
{
    char text[64];
    unsigned i, j;
    export_header(w, EXPORT_NIX);
    export_put(w, "# note: if the Nix sandbox is off, an action can read undeclared files\n"
                  "let\n"
                  "  input = path: builtins.path { inherit path; name = \"kiln-input\"; };\n");
    for (i = 0; i < o->count; ++i) {
        const BuildRule *r = &g->rule[o->slot[i]];
        size_t start;
        snprintf(text, sizeof(text), "  a%u = derivation {\n    name = \"a%u\";\n", i, i);
        export_put(w, text);
        export_put(w, "    system = builtins.currentSystem;\n    builder = \"/bin/sh\";\n"
                      "    args = [ \"-c\" \"");
        start = w->used;
        shell_nix(w, r, i);
        export_escape(w, start, "\\\"$", '\\');
        export_put(w, "\" ];\n    outputs = [");
        for (j = 0; j < r->count; ++j) {
            snprintf(text, sizeof(text), " \"o%u\"", j);
            export_put(w, text);
        }
        export_put(w, " ];\n    tool = input ./bin");
        export_put(w, r->cmd.tool.path);
        export_put(w, ";\n");
        nix_inputs(w, g, o, i);
        export_put(w, "  };\n");
    }
    export_put(w, "in\n{ all = [");
    for (i = 0; i < o->count; ++i)
        for (j = 0; j < g->rule[o->slot[i]].count; ++j) {
            snprintf(text, sizeof(text), " a%u.o%u", i, j);
            export_put(w, text);
        }
    export_put(w, " ]; }\n");
}

/* The refusals in the order of the contract. The JSON graph refuses nothing. */
static const char *export_refusal(const BuildGraph *g, const ExportOrder *o, ExportForm form,
                                  unsigned *action)
{
    int run = form == EXPORT_NINJA || form == EXPORT_MAKE || form == EXPORT_NIX;
    unsigned i, j;
    for (i = 0; form != EXPORT_GRAPH && i < o->count; ++i) {
        const BuildRule *r = &g->rule[o->slot[i]];
        unsigned kinds = 0;
        *action = i;
        for (j = 0; j < r->count; ++j)
            if (!strncasecmp(r->outputs[j].path, ".kiln/", 6))
                return "reserved-root";
        for (j = 0; j < r->cmd.argc; ++j)
            kinds |= 1u << r->cmd.args[j].kind;
        if (run && !r->cmd.tool.deterministic)
            return "nondeterministic";
        if (kinds & (1u << ARG_PACK))
            return "pack";
        if (run && kinds & (1u << ARG_DISCOVER))
            return "discovery";
        if (form == EXPORT_MAKE && r->count > 1)
            return "many-outputs";
    }
    return NULL;
}

static int export_file(const char *path, const BuildGraph *g, const ExportOrder *o,
                       ExportForm form)
{
    TableWriter w = {0};
    int fd, ok;
    w.out = malloc(EXPORT_BYTES);
    w.cap = w.out ? EXPORT_BYTES : 0;
    if (form == EXPORT_NINJA)
        ninja_text(&w, g, o);
    else if (form == EXPORT_MAKE)
        make_text(&w, g, o);
    else if (form == EXPORT_NIX)
        nix_text(&w, g, o);
    else if (form == EXPORT_GRAPH)
        graph_text(&w, g, o);
    else
        compdb_text(&w, g, o);
    fd = w.full ? -1 : native_create(path);
    ok = fd >= 0 && native_finish(fd, native_write(fd, w.out, w.used));
    free(w.out);
    return ok;
}

/* The compile database has no place for a header, so its graph is written
   next to it, and first. */
static int export_build(const PlanRequest *p)
{
    const BuildGraph *g = &p->graph;
    ExportForm form = native->form;
    NativeWork w = {NULL, NULL, NULL, NULL};
    ExportOrder order;
    unsigned action = 0;
    const char *reason;
    char *beside = NULL;
    int stopped, ok = 0;
    export_order(g, &order);
    reason = export_refusal(g, &order, form, &action);
    if (!reason && native_space(&w, native->out)) {
        if (form == EXPORT_COMPDB)
            beside = native_join(native->out, strlen(native->out), ".graph.json");
        ok = export_file(w.made, g, &order, form) &&
             (form != EXPORT_COMPDB ||
              (beside && export_file(w.source, g, &order, EXPORT_GRAPH)));
    }
    stopped = native_stopped();
    if (ok && !stopped)
        ok = (!beside || native_rename(w.source, beside)) && native_rename(w.made, native->out);
    native_clear(&w);
    free(beside);
    if (stopped)
        return 1;
    fputs("{\"schema\":\"kiln-export-v1\",", stdout);
    if (reason)
        printf("\"error\":\"EXPORT_UNSUPPORTED\",\"format\":\"%s\",\"reason\":\"%s\",\"action\":%u}\n",
               export_name[form], reason, action);
    else
        printf("%s\"format\":\"%s\"}\n", ok ? "" : "\"error\":\"OUT_WRITE\",", export_name[form]);
    return !ok;
}

static int process(File *file, Mode mode, char *canonical, const char *path,
                   const char *db, Invocation *inv)
{
    size_t length;
    if (!parse(file) || !print_file(file, canonical, &length))
        return report(file, mode);

    if (mode == CHECK || mode == CHECK_PROOF) {
        if (file->external)
            check_project(file, path, db);
        else
            check_file(file);
        if (file->plan && !file->error.code) {
            if (file->plan->found) {
                if (mode == CHECK_PROOF)
                    return air_prove_input(&file->plan->graph);
                if (inv) {
                    int status = file_command(file, inv);
                    return file->error.code ? report(file, mode) : status;
                }
                if (native)
                    return native->form ? export_build(file->plan) : native_build(file->plan);
                print_plan(file->plan);
                return 0;
            }
            if (mode == CHECK_PROOF)
                refuse(file, (Position){0, 0}, "AIR_NAME", "unknown circuit",
                       "give a checked prove item in the file");
            else if (file->plan->effect)
                refuse(file, (Position){0, 0}, "ACT_NAME", "unknown effect",
                       "give a checked Act definition in the file");
            else
                refuse(file, (Position){0, 0}, "PLAN_TARGET", "unknown target",
                       "give a checked target in the file");
        }
        return report(file, mode);
    }
    if (mode == CHECK_FORMAT) {
        if (length == file->source.len && !memcmp(canonical, file->source.data, length))
            return 0;
        fputs("langc: FMT_DIFF: run langc fmt FILE to print the canonical text\n", stderr);
        return 1;
    }
    if (fwrite(canonical, 1, length, stdout) != length) {
        fputs("langc: IO: cannot write the canonical text\n", stderr);
        return 2;
    }
    return 0;
}

static int run(const char *path, Mode mode, const char *db, const char *target,
               Invocation *inv)
{
    File file = {0};
    PlanRequest request = {0};
    BuildAct effect;
    char *source = malloc(MAX_BYTES + 1);
    char *canonical = malloc(MAX_BYTES);
    int status;
    if (target) {
        request.target = target;
        request.circuit = mode == CHECK_PROOF;
        if (inv && inv->op == PERFORM)
            request.effect = &effect;
        file.plan = &request;
    }
    file.arena = calloc(MAX_SLOTS, sizeof(Slot));
    if (!source || !canonical || !file.arena) {
        refuse(&file, (Position){0, 0}, "LIMIT_SIZE", "cannot allocate the syntax buffers",
               "free memory and try again");
        status = report(&file, mode);
    } else if (!read_source(&file, path, source)) {
        status = report(&file, mode);
    } else {
        status = process(&file, mode, canonical, path, db, inv);
    }
    free(file.arena);
    free(canonical);
    free(source);
    if (fflush(stdout) || ferror(stdout)) {
        fputs("langc: IO: cannot write the result\n", stderr);
        return 2;
    }
    return status;
}

static int plain_word(const char *s)
{
    return *s && strncmp(s, "--", 2);
}

/* PORT of serve: 0 to 65535 in decimal, with no sign and no leading zero. -1 for each other text. */
static int port_number(const char *text)
{
    const size_t digits = strspn(text, "0123456789");
    int port;
    if (!digits || digits > 5 || text[digits] || (digits > 1 && *text == '0'))
        return -1;
    port = atoi(text);
    return port <= 65535 ? port : -1;
}

static ExportForm export_form(const char *word)
{
    return !strcmp(word, "--ninja") ? EXPORT_NINJA :
           !strcmp(word, "--make") ? EXPORT_MAKE :
           !strcmp(word, "--nix") ? EXPORT_NIX :
           !strcmp(word, "--graph") ? EXPORT_GRAPH :
           !strcmp(word, "--compdb") ? EXPORT_COMPDB : EXPORT_NONE;
}

/* build FILE TARGET -o OUT [--c99 | --ninja | --make | --nix | --graph |
   --compdb | --tcc PATH]. PATH can start with `--`. */
static int build_words(int argc, char **argv)
{
    return argc >= 6 && plain_word(argv[2]) && plain_word(argv[3]) &&
           !strcmp(argv[4], "-o") && plain_word(argv[5]) &&
           (argc == 6 || (argc == 7 && (!strcmp(argv[6], "--c99") || export_form(argv[6]))) ||
            (argc == 8 && !strcmp(argv[6], "--tcc") && *argv[7]));
}

static int build_command(int argc, char **argv, const char *db)
{
    Invocation inv = {0};
    Native command;
    int status;
    if (!build_words(argc, argv))
        return usage();
    if (!file_begin(&inv)) {
        puts("{\"schema\":\"kiln-host-v1\",\"error\":\"Io\"}");
        return 1;
    }
    command.out = argv[5];
    command.compiler = argc == 8 ? argv[7] : "tcc";
    command.form = argc == 7 ? export_form(argv[6]) : EXPORT_NONE;
    command.c99 = argc == 7 && !command.form;
    command.stop = inv.options.stop;
    native = &command;
    status = run(argv[2], CHECK, db, argv[3], NULL);
    native = NULL;
    return file_end(status);
}

int main(int argc, char **argv)
{
    const char *db = "kiln.db", *record = NULL;
    File file = {0};
    Verb verb;
    if (argc == 2 && !strcmp(argv[1], "--version")) {
        puts(VERSION);
        return 0;
    }
    if (argc >= 3 && !strcmp(argv[1], "fmt")) {
        if (argc == 4 && !strcmp(argv[2], "--check"))
            return run(argv[3], CHECK_FORMAT, db, NULL, NULL);
        if (argc == 3 && strncmp(argv[2], "--", 2))
            return run(argv[2], FORMAT, db, NULL, NULL);
        return usage();
    }
    if (argc >= 4 && !strcmp(argv[1], "--db") && argv[2][0]) {
        db = argv[2];
        argv += 2;
        argc -= 2;
    }
    /* Only the servers and the form of verify with two files take a record directory. */
    if (argc >= 2 && !strcmp(argv[1], "--record")) {
        const int port = argc == 5 && !strcmp(argv[3], "serve") ? port_number(argv[4]) : -1;
        if (argc == 4 && plain_word(argv[2]) && !strcmp(argv[3], "mcp"))
            return air_verify_mcp(argv[2]);
        if (port >= 0 && plain_word(argv[2]))
            return air_verify_serve(argv[2], (unsigned)port);
        if (argc != 6 || !plain_word(argv[2]) || strcmp(argv[3], "verify"))
            return usage();
        record = argv[2];
        argv += 2;
        argc -= 2;
    }
    if (argc >= 2 && !strcmp(argv[1], "build"))
        return build_command(argc, argv, db);
    if (argc >= 2 && !strcmp(argv[1], "--root")) {
        Invocation inv = {0};
        if (!file_arguments(argc, argv, &inv)) {
            fputs("usage: langc [--db DB] --root DIR OP [OPTIONS] FILE NAME [LOC]\n", stderr);
            return 2;
        }
        if (!file_begin(&inv)) {
            puts("{\"schema\":\"kiln-host-v1\",\"error\":\"Io\"}");
            return 1;
        }
        return file_end(run(inv.file, CHECK, db, inv.target, &inv));
    }
    if (argc == 4 && !strcmp(argv[1], "check") && !strcmp(argv[2], "--json"))
        return run(argv[3], CHECK, db, NULL, NULL);
    if (argc == 5 && !strcmp(argv[1], "check") && !strcmp(argv[2], "--memory")) {
        Invocation inv = {0};
        if (!*argv[3] || !*argv[4] || !strncmp(argv[3], "--", 2) ||
            !strncmp(argv[4], "--", 2))
            return usage();
        inv.op = MEMORY;
        return run(argv[3], CHECK, db, argv[4], &inv);
    }
    if (argc == 3 && !strcmp(argv[1], "verify"))
        return air_verify_input(argv[2]);
    if (argc == 4 && !strcmp(argv[1], "verify") && plain_word(argv[2]) && plain_word(argv[3]))
        return air_verify_files(argv[2], argv[3], record);
    if (argc == 4 && !strcmp(argv[1], "prove"))
        return run(argv[2], CHECK_PROOF, db, argv[3], NULL);
    if (argc == 4 && !strcmp(argv[1], "plan"))
        return run(argv[2], CHECK, db, argv[3], NULL);
    if (argc == 3 && !strcmp(argv[1], "add"))
        verb = ADD_TEXT;
    else if (argc == 3 && !strcmp(argv[1], "update"))
        verb = UPDATE_TEXT;
    else if (argc == 3 && !strcmp(argv[1], "export"))
        verb = EXPORT_TEXT;
    else if (argc == 4 && !strcmp(argv[1], "rename"))
        verb = RENAME_NAME;
    else if (argc == 4 && !strcmp(argv[1], "query") && query_form(argv[2]) >= 0)
        verb = QUERY_DB;
    else
        return usage();
    store_command(&file, db, verb, argv[2], argc == 4 ? argv[3] : NULL);
    if (fflush(stdout) || ferror(stdout))
        return 2;
    return report(&file, FORMAT);
}
