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

/* langc build. Only build_command sets the pointer `native`, so run and
   process keep their parameters. */
typedef struct {
    const char *out, *compiler;
    int c99;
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

static int native_source(const char *path, const PlanRequest *p)
{
    size_t cap = NATIVE_TABLE + strlen(p->target);
    unsigned char *table = malloc(cap);
    size_t n = table ? plan_table(p, table, cap) : 0;
    int ok = 0, fd = -1;
    if (n)
        do
            fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        while (fd < 0 && errno == EINTR);
    if (fd >= 0) {
        ok = native_unit(fd, table, n) && native_sync(fd);
        /* After EINTR the descriptor can be closed already. */
        ok &= !close(fd) || errno == EINTR;
    }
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
static int native_build(const PlanRequest *p)
{
    static const char *const code[] = {"", "COMPILER_START", "OUT_WRITE", "COMPILER_EXIT"};
    NativeWork w = {NULL, NULL, NULL, NULL};
    NativeFault fault = native_make(p, &w);
    sigset_t mask;
    int stopped;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigprocmask(SIG_BLOCK, &mask, NULL);
    stopped = *native->stop != 0;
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
                    return native_build(file->plan);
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

/* build FILE TARGET -o OUT [--c99 | --tcc PATH]. PATH can start with `--`. */
static int build_words(int argc, char **argv)
{
    return argc >= 6 && plain_word(argv[2]) && plain_word(argv[3]) &&
           !strcmp(argv[4], "-o") && plain_word(argv[5]) &&
           (argc == 6 || (argc == 7 && !strcmp(argv[6], "--c99")) ||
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
    command.c99 = argc == 7;
    command.stop = inv.options.stop;
    native = &command;
    status = run(argv[2], CHECK, db, argv[3], NULL);
    native = NULL;
    return file_end(status);
}

int main(int argc, char **argv)
{
    const char *db = "kiln.db";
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
