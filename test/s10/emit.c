/* The command `langc build FILE TARGET -o OUT [--c99 | --tcc PATH]`.
   Usage: emit-test LANGC TCC CORE WORK. LANGC and TCC are absolute paths,
   CORE is the output of `textgen --c`, WORK is an existing folder. The
   test makes one new folder in WORK and removes it when all checks pass.
   When argv[1] is -std=c99, this program is a false compiler (e_fake).
   Each expected value comes from the documents, from the text of a plan or
   from table.h. Only these three come from the program under test:
   - The reply to a refused FILE or TARGET (a row with error NULL) is that
     of `langc plan`. e_refused compares its exit and its code with
     NATIVE.md.
   - In e_stored, the plan of the direct file (`langc plan`) is the expected
     plan of each import form that has the same rules (e_form).
   - In e_pins, each hash comes from `langc query`. */
#define _GNU_SOURCE
#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#include <dirent.h>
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

#include "../../src/build.h"
#include "table.h"

#define E_MARK "KILN_TEST_MARK"
#define E_OLD "old\n"

enum { E_WORDS = 12, E_TEXT = 65536, E_FILE = 1048576, E_NAMES = 64 };
/* 4000 waits of 5 ms or more: the limit of each wait is about 20 s. */
enum { E_WAITS = 4000, E_LOST = -1000 };

typedef struct { int ok; size_t n; char data[E_FILE]; } EBlob;
typedef struct { int status, whole; size_t n[2]; char data[2][E_TEXT]; } EReply;
/* path NULL: the environment has no PATH. */
typedef struct { const char *dir, *path, *mark; unsigned mask; } EPlace;
typedef struct { char text[E_NAMES * 260]; } ENames;
/* where is a location of the plan. slots and reach are what `impact` must
   give for it: each name with its slot, and the slots that depend on where.
   The three texts come by hand from the text of the plan and RUN.md. */
typedef struct {
    const char *file, *where, *slots, *reach;
    PlanRequest plan;
    PlanTable table;
    EBlob want;
} EPlan;

/* error NULL: the reply is that of `langc plan FILE TARGET`. old: do the
   case again with an OUT that has old content. */
typedef struct {
    const char *name, *file, *target, *out, *form, *tool, *error;
    int old;
} ECase;

static unsigned e_checks, e_failed;
static const char *e_langc, *e_tcc, *e_root, *e_in, *e_out, *e_err, *e_mark;
static const char *e_home, *e_plans, *e_outs, *e_other, *e_empty, *e_fakes;
static const char *e_bad, *e_broken, *e_missing, *e_bare, *e_sys, *e_deft, *e_named;
static const char *e_loud, *e_skip[2], *e_unfit[2];
static EBlob e_core;
static EPlan e_many, e_alias, e_kinds;

/* What the false compiler `loud` writes. It has no newline at its end. */
static const char e_loud_text[] = "kiln-native.c:7: error: a known text\nand 100% of it";

static const char e_usage_text[] =
    "usage: langc --version | langc fmt [--check] FILE | langc [--db DB] "
    "check --json FILE | plan FILE TARGET | add FILE | update FILE | rename NAME NEW | "
    "export DIR | query FORM KEY\n";
static const char e_runner_text[] =
    "usage: runner --root DIR dry-run|build|explain|impact [OPTIONS] [LOC]\n";
static const char e_loc_out[] = "{\"schema\":\"kiln-native-v1\",\"error\":\"PLAN_LOC\"}\n";
static const char e_loc_err[] =
    "langc: PLAN_LOC: 0:0: unknown location; "
    "give a location of the selected graph\n";

static void e_check(int ok, const char *name, const char *part)
{
    ++e_checks;
    if (!ok) {
        ++e_failed;
        printf("FAIL %s: %s\n", name, part);
    }
}

/* A fault of the test itself, not a check. */
static void e_need(int ok, const char *what)
{
    if (!ok) {
        fprintf(stderr, "emit-test: cannot continue: %s\n", what);
        exit(2);
    }
}

/* Texts stay until the end of the program. */
static const char *e_glue(const char *a, char sep, const char *b)
{
    static char text[1 << 19];
    static size_t used;
    size_t n = strlen(a) + strlen(b) + 2;
    char *s = text + used;
    e_need(n <= sizeof(text) - used, "space for paths");
    snprintf(s, n, "%s%c%s", a, sep, b);
    used += n;
    return s;
}

static const char *e_join(const char *dir, const char *name)
{
    return e_glue(dir, '/', name);
}

/* Files and folders. */

static int e_read(const char *path, char *data, size_t cap, size_t *count)
{
    int fd = open(path, O_RDONLY);
    size_t n = 0;
    ssize_t got = 1;
    *count = 0;
    data[0] = 0;
    if (fd < 0)
        return 0;
    while (got > 0 && n < cap - 1) {
        got = read(fd, data + n, cap - 1 - n);
        n += got > 0 ? (size_t)got : 0;
    }
    close(fd);
    data[n] = 0;
    *count = n;
    return !got;
}

static void e_load(const char *path, EBlob *b)
{
    b->ok = e_read(path, b->data, sizeof(b->data), &b->n);
}

static int e_put(const char *path, const char *data, size_t n)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    size_t done = 0;
    ssize_t got = 1;
    if (fd < 0)
        return 0;
    while (done < n && got > 0) {
        got = write(fd, data + done, n - done);
        done += got > 0 ? (size_t)got : 0;
    }
    return !close(fd) && done == n;
}

static int e_order(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/* The sorted names in a folder, one on a line. */
static void e_list(const char *dir, ENames *names)
{
    static char item[E_NAMES][256];
    char *sorted[E_NAMES];
    struct dirent *entry;
    DIR *d = opendir(dir);
    size_t n = 0, used = 0, i;
    names->text[0] = 0;
    if (!d) {
        strcpy(names->text, "no folder");
        return;
    }
    while (n < E_NAMES && (entry = readdir(d)))
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..")) {
            snprintf(item[n], sizeof(item[n]), "%s", entry->d_name);
            sorted[n] = item[n];
            ++n;
        }
    closedir(d);
    qsort(sorted, n, sizeof(sorted[0]), e_order);
    for (i = 0; i < n; ++i)
        used += (size_t)snprintf(names->text + used, sizeof(names->text) - used, "%s\n",
                                 sorted[i]);
}

static int e_is_old(const char *path)
{
    static EBlob b;
    e_load(path, &b);
    return b.ok && b.n == strlen(E_OLD) && !memcmp(b.data, E_OLD, b.n);
}

static int e_drop(const char *path, const struct stat *st, int kind, struct FTW *where)
{
    (void)st;
    (void)kind;
    (void)where;
    return remove(path);
}

/* Child processes. The replies go to files, so no pipe can block. */

static void e_nap(void)
{
    struct timespec t;
    t.tv_sec = 0;
    t.tv_nsec = 5000000;
    nanosleep(&t, NULL);
}

static pid_t e_start(const char *program, const EPlace *at, const char *const *words)
{
    char *argv[E_WORDS + 2];
    int in, out, err;
    unsigned i;
    pid_t pid;
    argv[0] = (char *)program;
    for (i = 0; i < E_WORDS && words[i]; ++i)
        argv[i + 1] = (char *)words[i];
    argv[i + 1] = NULL;
    fflush(stdout);
    pid = fork();
    if (pid)
        return pid;
    in = open(e_in, O_RDONLY);
    out = open(e_out, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    err = open(e_err, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (in < 0 || out < 0 || err < 0 || chdir(at->dir) ||
        (at->path ? setenv("PATH", at->path, 1) : unsetenv("PATH")) ||
        (at->mark ? setenv(E_MARK, at->mark, 1) : unsetenv(E_MARK)) ||
        dup2(in, 0) < 0 || dup2(out, 1) < 0 || dup2(err, 2) < 0)
        _exit(126);
    close(in);
    close(out);
    close(err);
    umask((mode_t)at->mask);
    execv(program, argv);
    _exit(127);
}

static int e_status(int status)
{
    return WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status);
}

/* After the limit, kill the child. Its status is then E_LOST. */
static int e_reap(pid_t pid)
{
    int status = 0;
    unsigned i;
    pid_t got = 0;
    for (i = 0; i < E_WAITS && !got; ++i) {
        got = waitpid(pid, &status, WNOHANG);
        if (!got)
            e_nap();
    }
    if (got == pid)
        return e_status(status);
    kill(pid, SIGKILL);
    waitpid(pid, &status, 0);
    return E_LOST;
}

static void e_take(int status, EReply *r)
{
    r->status = status;
    r->whole = e_read(e_out, r->data[0], sizeof(r->data[0]), &r->n[0]);
    r->whole &= e_read(e_err, r->data[1], sizeof(r->data[1]), &r->n[1]);
}

static void e_run(const char *program, const EPlace *at, const char *const *words, EReply *r)
{
    pid_t pid = e_start(program, at, words);
    e_need(pid > 0, "fork");
    e_take(e_reap(pid), r);
}

/* build FILE TARGET -o OUT [FORM [TOOL]] */
static void e_words(const char **words, const char *file, const char *target,
                    const char *out, const char *form, const char *tool)
{
    words[0] = "build";
    words[1] = file;
    words[2] = target;
    words[3] = "-o";
    words[4] = out;
    words[5] = form;
    words[6] = form ? tool : NULL;
    words[7] = NULL;
}

static void e_build(const EPlace *at, const char *file, const char *target, const char *out,
                    const char *form, const char *tool, EReply *r)
{
    const char *words[8];
    e_words(words, file, target, out, form, tool);
    e_run(e_langc, at, words, r);
}

/* Expected replies. */

static const char *e_error(const char *code)
{
    static char text[128];
    snprintf(text, sizeof(text), "{\"schema\":\"kiln-native-v1\",\"error\":\"%s\"}\n", code);
    return text;
}

static const char *e_ready(const char *target, const char *form)
{
    static char text[512];
    snprintf(text, sizeof(text),
             "{\"schema\":\"kiln-native-v1\",\"target\":\"%s\",\"form\":\"%s\"}\n", target, form);
    return text;
}

static int e_stream(const EReply *r, int which, const char *text)
{
    return r->whole && r->n[which] == strlen(text) &&
           !memcmp(r->data[which], text, r->n[which]);
}

/* err NULL: stderr has no exact definition, so it is not a check. */
static void e_reply(const EReply *r, const char *name, const char *out, const char *err,
                    int status)
{
    char part[64];
    snprintf(part, sizeof(part), "exit %d, not %d", r->status, status);
    e_check(e_stream(r, 0, out), name, "stdout");
    if (err)
        e_check(e_stream(r, 1, err), name, "stderr");
    e_check(r->status == status, name, part);
}

static int e_same(const EBlob *a, const EBlob *b)
{
    return a->ok && b->ok && a->n == b->n && !memcmp(a->data, b->data, a->n);
}

static void e_match(const char *name, const EBlob *got, const EBlob *want)
{
    char part[128];
    size_t i = 0;
    while (i < got->n && i < want->n && got->data[i] == want->data[i])
        ++i;
    snprintf(part, sizeof(part), "exact bytes, %lu, not %lu, first difference at %lu",
             (unsigned long)got->n, (unsigned long)want->n, (unsigned long)i);
    e_check(e_same(got, want), name, part);
}

/* The kind of a name, 0 if there is no such name. A link is not followed. */
static unsigned e_kind(const char *path)
{
    struct stat st;
    return lstat(path, &st) ? 0u : (unsigned)(st.st_mode & S_IFMT);
}

/* Two spellings of one name. A link is not followed. */
static int e_twin(const char *a, const char *b)
{
    struct stat x, y;
    return !lstat(a, &x) && !lstat(b, &y) && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
}

static int e_mode(const char *path, unsigned mode)
{
    struct stat st;
    return !stat(path, &st) && S_ISREG(st.st_mode) &&
           ((unsigned)st.st_mode & 07777u) == mode;
}

/* A runner with no arguments, then one that must read its table, then one
   that must show the table of p. */
static void e_works(const char *name, const char *program, const EPlan *p)
{
    static EReply r;
    const char *none[] = {NULL};
    const char *lost[] = {"--root", NULL, "explain", "nowhere", NULL};
    const char *found[] = {"--root", NULL, "impact", NULL, NULL};
    char want[512];
    EPlace at = {e_home, e_sys, NULL, 022};
    lost[1] = found[1] = e_empty;
    found[3] = p->where;
    snprintf(want, sizeof(want), "{\"schema\":\"kiln-impact-v1\",\"target\":\"%s\","
             "\"location\":\"%s\",\"slots\":%s,\"reachable\":%s}\n",
             p->plan.target, p->where, p->slots, p->reach);
    e_run(program, &at, none, &r);
    e_check(e_stream(&r, 0, "") && e_stream(&r, 1, e_runner_text) && r.status == 2, name,
            "runner usage");
    e_run(program, &at, lost, &r);
    e_check(e_stream(&r, 0, e_loc_out) && e_stream(&r, 1, e_loc_err) && r.status == 1, name,
            "runner accepts its table and refuses an unknown location");
    e_run(program, &at, found, &r);
    e_check(e_stream(&r, 0, want) && e_stream(&r, 1, "") && !r.status, name,
            "runner has the table of this plan");
}

/* The expected source: the core text, the table, main. */

static void e_add(EBlob *b, const char *text)
{
    size_t n = strlen(text);
    e_need(n < sizeof(b->data) - b->n, "space for the source");
    memcpy(b->data + b->n, text, n);
    b->n += n;
}

static void e_expect(EPlan *p)
{
    char item[64];
    size_t i;
    want_plan(&p->table, &p->plan);
    memcpy(&p->want, &e_core, sizeof(e_core));
    snprintf(item, sizeof(item), "static const unsigned char kiln_plan[%lu] = {\n",
             (unsigned long)p->table.count);
    e_add(&p->want, item);
    for (i = 0; i < p->table.count; ++i) {
        snprintf(item, sizeof(item), "%u,%s", (unsigned)p->table.bytes[i],
                 i % 12 == 11 || i + 1 == p->table.count ? "\n" : "");
        e_add(&p->want, item);
    }
    e_add(&p->want, "};\n"
                    "int main(int argc, char **argv)\n"
                    "{\n"
                    "    return native_main(argc, argv, kiln_plan, sizeof(kiln_plan));\n"
                    "}\n");
}

/* Plans, built by hand from the text of the two plan files. */

static void e_loc(Location *loc, const char *path, int source)
{
    strcpy(loc->path, path);
    loc->source = source;
}

static BuildRule *e_slot(PlanRequest *p, const char *name)
{
    strcpy(p->name[p->graph.count], name);
    return &p->graph.rule[p->graph.count++];
}

static void e_tool(BuildRule *r, const char *path, char digit, int deterministic)
{
    strcpy(r->cmd.tool.path, path);
    memset(r->cmd.tool.digest.hex, digit, HASH_LEN);
    r->cmd.tool.deterministic = deterministic;
}

static void e_limits(BuildRule *r, unsigned seconds, unsigned out, unsigned err)
{
    r->cmd.seconds = seconds;
    r->cmd.stdout_cap = out;
    r->cmd.stderr_cap = err;
}

static void e_env(BuildRule *r, const char *name, const char *value)
{
    BuildBinding *b = &r->cmd.env[r->cmd.envc++];
    strcpy(b->name, name);
    strcpy(b->value, value);
}

static void e_arg(BuildRule *r, ArgKind kind, const char *path, int source)
{
    BuildArg *a = &r->cmd.args[r->cmd.argc++];
    a->kind = kind;
    e_loc(&a->loc, path, source);
}

static void e_output(BuildRule *r, const char *path)
{
    e_loc(&r->outputs[r->count++], path, 0);
}

static void e_graph(PlanRequest *p, const char *target, unsigned capacity, unsigned workers,
                    unsigned worker_cap)
{
    p->target = target;
    p->graph.capacity = capacity;
    p->graph.workers = workers;
    p->graph.worker_cap = worker_cap;
}

/* The digest texts are 64 equal digits, as e_tool makes them. */
#define E_HEX(eight) eight eight eight eight eight eight eight eight

static const char e_head[] =
    "def src : Root := sourceRoot \"src\"\n"
    "def out : Root := outputRoot \"obj\"\n"
    "def seed : Loc src := loc src \"seed.c\"\n"
    "def text : Loc src := loc src \"comment.c\"\n"
    "def x : Loc out := loc out \"a.o\"\n"
    "def w : Loc out := loc out \"a.d\"\n"
    "def y : Loc out := loc out \"b.o\"\n"
    "def z : Loc out := loc out \"c.o\"\n"
    "def bin : Loc out := loc out \"app\"\n"
    "def ha : Digest := digest \"" E_HEX("aaaaaaaa") "\"\n"
    "def hb : Digest := digest \"" E_HEX("bbbbbbbb") "\"\n"
    "tool cca : Tool := program \"/tools/cca\" ha true\n"
    "tool ccb : Tool := program \"/tools/ccb\" hb false\n"
    "def bare : Settings := settings (loc out \"worka\") (limits 1 101 201) nil\n"
    "def full : Settings := settings (loc out \"workb\") (limits 2 102 202) "
    "(cons (binding \"LANG\" \"C\") (cons (binding \"MODE\" \"fast\") nil))\n"
    "def baseCmd : Cmd := command cca full "
    "(cons (readArg seed) (cons (writeArg x) (cons (writeArg w) nil)))\n"
    "rule base : Rule := action baseCmd (cons (output x) (cons (output w) nil))\n";

/* The rules and the target are apart: e_stored puts them in two files. */
#define E_RULES \
    "rule left : Rule := action (command ccb bare (cons (readArg x) " \
    "(cons (readArg text) (cons (writeArg y) nil)))) (cons (output y) nil)\n" \
    "rule right : Rule := action (command cca bare (cons (readArg w) " \
    "(cons (writeArg z) nil))) (cons (output z) nil)\n" \
    "rule link : Rule := action (command ccb full (cons (readArg y) " \
    "(cons (readArg z) (cons (writeArg bin) nil)))) (cons (output bin) nil)\n"
#define E_TARGET(base, left, right, link) \
    "target all : Graph 5 3 := graph 2 " \
    "(cons " base " (cons " left " (cons " right " (cons " link " nil))))\n"

static const char e_many_text[] = E_RULES E_TARGET("base", "left", "right", "link");

static void e_bare_rule(BuildRule *r)
{
    e_loc(&r->cmd.cwd, "obj/worka", 0);
    e_limits(r, 1, 101, 201);
}

static void e_full_rule(BuildRule *r)
{
    e_loc(&r->cmd.cwd, "obj/workb", 0);
    e_limits(r, 2, 102, 202);
    e_env(r, "LANG", "C");
    e_env(r, "MODE", "fast");
}

static void e_base_rule(BuildRule *r)
{
    e_tool(r, "/tools/cca", 'a', 1);
    e_full_rule(r);
    e_arg(r, ARG_READ, "src/seed.c", 1);
    e_arg(r, ARG_WRITE, "obj/a.o", 0);
    e_arg(r, ARG_WRITE, "obj/a.d", 0);
    e_output(r, "obj/a.o");
    e_output(r, "obj/a.d");
}

/* Graph 5 3 := graph 2: capacity 5, worker cap 3, workers 2. */
static void e_many_plan(PlanRequest *p)
{
    BuildRule *r;
    e_graph(p, "all", 5, 2, 3);
    e_base_rule(e_slot(p, "base"));
    r = e_slot(p, "left");
    e_tool(r, "/tools/ccb", 'b', 0);
    e_bare_rule(r);
    e_arg(r, ARG_READ, "obj/a.o", 0);
    e_arg(r, ARG_READ, "src/comment.c", 1);
    e_arg(r, ARG_WRITE, "obj/b.o", 0);
    e_output(r, "obj/b.o");
    r = e_slot(p, "right");
    e_tool(r, "/tools/cca", 'a', 1);
    e_bare_rule(r);
    e_arg(r, ARG_READ, "obj/a.d", 0);
    e_arg(r, ARG_WRITE, "obj/c.o", 0);
    e_output(r, "obj/c.o");
    r = e_slot(p, "link");
    e_tool(r, "/tools/ccb", 'b', 0);
    e_full_rule(r);
    e_arg(r, ARG_READ, "obj/b.o", 0);
    e_arg(r, ARG_READ, "obj/c.o", 0);
    e_arg(r, ARG_WRITE, "obj/app", 0);
    e_output(r, "obj/app");
}

/* Each kind of argument, and a cwd in a source root. The literal has a
   trigraph, so its question marks are split here. */
static const char e_kinds_text[] =
    "def header : Loc src := loc src \"seed.h\"\n"
    "def kit : Loc src := loc src \"kit\"\n"
    "def sited : Settings := settings (loc src \"here\") (limits 300 0 65535) nil\n"
    "rule every : Rule := action (command ccb sited "
    "(cons (literal \"say \\\"%s %n\\\" ?\?/ C:\\\\dir\\\\ 100%\") "
    "(cons (readArg seed) (cons (discoverArg header) (cons (packArg kit) "
    "(cons (writeArg x) nil)))))) (cons (output x) nil)\n"
    "target kinds : Graph 1 1 := graph 1 (cons every nil)\n";

static void e_kinds_plan(PlanRequest *p)
{
    BuildRule *r;
    e_graph(p, "kinds", 1, 1, 1);
    r = e_slot(p, "every");
    e_tool(r, "/tools/ccb", 'b', 0);
    e_loc(&r->cmd.cwd, "src/here", 1);
    e_limits(r, 300, 0, 65535);
    e_arg(r, ARG_LITERAL, "say \"%s %n\" ?\?/ C:\\dir\\ 100%", 0);
    e_arg(r, ARG_READ, "src/seed.c", 1);
    e_arg(r, ARG_DISCOVER, "src/seed.h", 1);
    e_arg(r, ARG_PACK, "src/kit", 1);
    e_arg(r, ARG_WRITE, "obj/a.o", 0);
    e_output(r, "obj/a.o");
}

/* Two names for one action. */
static void e_alias_plan(PlanRequest *p, const char *target)
{
    e_graph(p, target, 2, 1, 1);
    e_base_rule(e_slot(p, "base"));
    e_base_rule(e_slot(p, "other"));
}

/* Wait for a signal. The alarm ends the process if the test cannot. */
static void e_wait(void)
{
    alarm(60);
    for (;;)
        pause();
}

/* A compiler that starts one child. The mark has the two pids in one line. */
static int e_slow(const char *mark)
{
    char text[64];
    pid_t child = mark ? fork() : -1;
    if (!child)
        e_wait();
    if (child < 0)
        return 3;
    snprintf(text, sizeof(text), "%ld %ld\n", (long)getpid(), (long)child);
    if (!e_put(mark, text, strlen(text))) {
        kill(child, SIGKILL);
        return 3;
    }
    e_wait();
    return 3;
}

/* The false compiler. The base name of argv[0] selects what it does. */
static int e_fake(int argc, char **argv)
{
    static ENames names;
    static EBlob source;
    const char *name = strrchr(argv[0], '/'), *mark = getenv(E_MARK), *out = NULL;
    char cwd[1024], copy[1100], c;
    FILE *f;
    int i;
    name = name ? name + 1 : argv[0];
    /* exit1 and exit0 write no file and no text. */
    if (!strcmp(name, "exit1") || !strcmp(name, "exit0"))
        return name[4] == '1';
    for (i = 1; i + 1 < argc; ++i)
        if (!strcmp(argv[i], "-o"))
            out = argv[i + 1];
    if (!strcmp(name, "slow"))
        return e_slow(mark);
    if (!out || !e_put(out, "made\n", 5))
        return 3;
    if (!strcmp(name, "crash"))
        raise(SIGKILL);
    if (!strcmp(name, "fail"))
        return 1;
    if (!strcmp(name, "loud"))
        return fputs(e_loud_text, stderr) < 0 ? 3 : 1;
    if (!strcmp(name, "lost"))
        return 127;
    if (strcmp(name, "args") || !mark)
        return 3;
    f = fopen(mark, "w");
    if (!f)
        return 3;
    for (i = 1; i < argc; ++i)
        fprintf(f, "arg %s\n", argv[i]);
    e_list(".", &names);
    fprintf(f, "names\n%sstdin %s\n", names.text, read(0, &c, 1) ? "open" : "end");
    fprintf(f, "self %s\npath %s\n", argv[0], getenv("PATH") ? getenv("PATH") : "none");
    fprintf(f, "cwd %s\n", getcwd(cwd, sizeof(cwd)) ? cwd : "none");
    snprintf(copy, sizeof(copy), "%s.c", mark);
    e_load("kiln-native.c", &source);
    if (fclose(f) || !source.ok || !e_put(copy, source.data, source.n))
        return 3;
    fputs("false out\n", stdout);
    fflush(stdout);
    fputs("false err\n", stderr);
    return 0;
}

/* Check the test itself: LANGC plan accepts the plan file, TCC accepts the
   expected source, and the runner accepts the expected table. This does not
   start LANGC build. */
static void e_control(const EPlan *p, const char *name)
{
    static EReply r;
    static const char *const words[] = {"-std=c99", "-Wall", "-Werror", "kiln-native.c",
                                        "-o", "runner", NULL};
    EPlace at = {e_other, e_sys, NULL, 022};
    const char *source = e_join(e_other, "kiln-native.c"), *out = e_join(e_other, "runner");
    const char *plan[4];
    char part[320];
    plan[0] = "plan";
    plan[1] = p->file;
    plan[2] = p->plan.target;
    plan[3] = NULL;
    e_run(e_langc, &at, plan, &r);
    snprintf(part, sizeof(part), "plan accepts the file, exit %d, stderr %.*s", r.status,
             (int)(r.n[1] < 200 ? r.n[1] : 200), r.data[1]);
    e_check(r.whole && r.n[0] && !r.n[1] && !r.status, name, part);
    e_need(e_put(source, p->want.data, p->want.n), "expected source");
    e_run(e_tcc, &at, words, &r);
    e_reply(&r, name, "", "", 0);
    e_works(name, out, p);
    unlink(source);
    unlink(out);
}

/* Check the compilers of the test: an unfit program does not start, `args`
   writes its mark, `loud` writes its text, a link to TCC compiles. */
static void e_fit(void)
{
    static const char name[] = "control: compilers";
    static const char *const words[] = {"-std=c99", "-Wall", "-Werror", "kiln-native.c",
                                        "-o", "runner", NULL};
    static EReply r;
    EPlace at = {e_other, e_sys, e_mark, 022};
    const char *source = e_join(e_other, "kiln-native.c"), *out = e_join(e_other, "runner");
    unsigned i;
    e_need(e_put(source, e_kinds.want.data, e_kinds.want.n), "expected source");
    unlink(e_mark);
    for (i = 0; i < 2; ++i) {
        e_run(e_join(e_unfit[i], "args"), &at, words, &r);
        e_check(r.status == 127, name, i ? "a script with no interpreter does not start"
                                         : "a text does not start");
    }
    e_check(!e_kind(e_mark), name, "no mark before `args` starts");
    e_run(e_join(e_fakes, "args"), &at, words, &r);
    e_reply(&r, name, "false out\n", "false err\n", 0);
    e_check(e_kind(e_mark) == S_IFREG, name, "`args` writes its mark");
    e_run(e_loud, &at, words, &r);
    e_check(e_stream(&r, 0, "") && e_stream(&r, 1, e_loud_text) && r.status == 1, name,
            "`loud` writes its text");
    unlink(out);
    e_run(e_join(e_home, "bin/mycc"), &at, words, &r);
    e_reply(&r, name, "", "", 0);
    e_works(name, out, &e_kinds);
    unlink(e_mark);
    unlink(source);
    unlink(out);
}

/* 1 and 7: exact source, a new OUT and an old OUT. */
static void e_exact(const EPlan *p, const char *name)
{
    static EReply r;
    static EBlob got;
    EPlace at = {e_home, e_bare, NULL, 022};
    const char *out = e_join(e_outs, "exact.c");
    int pass;
    for (pass = 0; pass < 2; ++pass) {
        char label[64];
        snprintf(label, sizeof(label), "%s, %s OUT", name, pass ? "old" : "new");
        if (pass)
            e_need(e_put(out, E_OLD, strlen(E_OLD)), "old OUT");
        e_build(&at, p->file, p->plan.target, out, "--c99", NULL, &r);
        e_reply(&r, label, e_ready(p->plan.target, "c99"), "", 0);
        e_load(out, &got);
        e_match(label, &got, &p->want);
        e_check(e_mode(out, 0644), label, "mode");
        unlink(out);
    }
}

/* 2: the three spellings, each with two values of umask. */
static void e_spellings(void)
{
    static const unsigned masks[] = {022, 077};
    static const char *const form[] = {NULL, "--c99", "--tcc"};
    static EReply r;
    static EBlob got;
    static ENames before, after;
    const char *out = e_join(e_outs, "spelled");
    unsigned i, j;
    for (i = 0; i < 2; ++i)
        for (j = 0; j < 3; ++j) {
            int text = j == 1, made;
            EPlace at = {NULL, NULL, NULL, 0};
            char name[64];
            at.dir = e_home;
            at.path = text ? e_bare : j ? e_sys : e_deft;
            at.mask = masks[i];
            snprintf(name, sizeof(name), "spelling %s, umask %03o", j ? form[j] : "default",
                     masks[i]);
            e_list(e_outs, &before);
            e_build(&at, e_many.file, e_many.plan.target, out, form[j], j == 2 ? e_tcc : NULL,
                    &r);
            e_reply(&r, name, e_ready(e_many.plan.target, text ? "c99" : "runner"), "", 0);
            e_load(out, &got);
            made = got.ok;
            e_check(e_mode(out, (text ? 0666u : 0777u) & ~masks[i]), name, "OUT and its mode");
            if (text)
                e_match(name, &got, &e_many.want);
            else
                e_works(name, out, &e_many);
            unlink(out);
            e_list(e_outs, &after);
            e_check(made && !strcmp(before.text, after.text), name, "only OUT is new");
        }
}

/* 3: each other spelling is the old usage reply. */

static const char *e_word(const char *word)
{
    if (word[0] != '@')
        return word;
    switch (word[1]) {
    case 'F':
        return e_many.file;
    case 'O':
        return e_join(e_outs, "never");
    case 'C':
        return e_tcc;
    case 'D':
        return e_join(e_root, "some.db");
    default:
        return e_missing;
    }
}

static void e_usage(void)
{
    static const char *const list[][E_WORDS] = {
        {"build"},
        {"build", "@F"},
        {"build", "@F", "all"},
        {"build", "@F", "all", "--c99"},
        {"build", "@F", "all", "--tcc", "@C"},
        {"build", "@F", "all", "@O"},
        {"build", "@F", "all", "@O", "--c99"},
        {"build", "@F", "all", "-o"},
        {"build", "@F", "all", "--c99", "-o"},
        {"build", "@F", "-o", "@O"},
        {"build", "", "all", "-o", "@O"},
        {"build", "@F", "", "-o", "@O"},
        {"build", "@F", "all", "-o", ""},
        {"build", "@F", "all", "-o", "", "--c99"},
        {"build", "@F", "all", "-o", "@O", "--tcc", ""},
        {"build", "--file", "all", "-o", "@O"},
        {"build", "@F", "--all", "-o", "@O"},
        {"build", "@F", "all", "-o", "--out"},
        {"build", "@F", "all", "-o", "--c99"},
        {"build", "@F", "all", "-o", "@O", "--c99", "--tcc", "@C"},
        {"build", "@F", "all", "-o", "@O", "--tcc", "@C", "--c99"},
        {"build", "@F", "all", "-o", "@O", "--c99", "--c99"},
        {"build", "@F", "all", "-o", "@O", "--tcc"},
        {"build", "--c99", "@F", "all", "-o", "@O"},
        {"build", "--tcc", "@C", "@F", "all", "-o", "@O"},
        {"build", "-o", "@O", "@F", "all"},
        {"build", "@F", "all", "--c99", "-o", "@O"},
        {"build", "@F", "all", "-o", "@O", "extra"},
        {"build", "@F", "all", "-o", "@O", ""},
        {"build", "@F", "all", "-o", "@O", "--c99", "extra"},
        {"build", "@F", "all", "-o", "@O", "--tcc", "@C", "extra"},
        {"build", "@F", "all", "-o", "@O", "--nope"},
        {"build", "@F", "all", "-o", "@O", "-c99"},
        {"build", "@F", "all", "--o", "@O"},
        {"build", "@M", "all", "-o", "@O", "extra"},
        {"--db", "@D", "build"},
        {"--db", "@D", "build", "@F", "all"},
        {"--db", "@D", "build", "@F", "all", "-o", "@O", "extra"},
        {"--db", "", "build", "@F", "all", "-o", "@O"}
    };
    static EReply r;
    static ENames before[2], after[2];
    static EBlob got;
    const char *words[E_WORDS + 1];
    const char *out = e_join(e_outs, "after-db");
    EPlace at = {e_home, e_deft, NULL, 022};
    unsigned i, j;
    for (i = 0; i < sizeof(list) / sizeof(list[0]); ++i) {
        char name[160];
        size_t used = (size_t)snprintf(name, sizeof(name), "usage");
        for (j = 0; j < E_WORDS && list[i][j]; ++j) {
            words[j] = e_word(list[i][j]);
            used += (size_t)snprintf(name + used, sizeof(name) - used, " %s",
                                     list[i][j][0] ? list[i][j] : "''");
        }
        words[j] = NULL;
        e_list(e_outs, &before[0]);
        e_list(e_home, &before[1]);
        e_run(e_langc, &at, words, &r);
        e_reply(&r, name, "", e_usage_text, 2);
        e_list(e_outs, &after[0]);
        e_list(e_home, &after[1]);
        e_check(!strcmp(before[0].text, after[0].text) &&
                !strcmp(before[1].text, after[1].text), name, "no OUT");
    }
    words[0] = "--db";
    words[1] = e_word("@D");
    e_words(words + 2, e_many.file, e_many.plan.target, out, "--c99", NULL);
    e_run(e_langc, &at, words, &r);
    e_reply(&r, "after --db DB", e_ready(e_many.plan.target, "c99"), "", 0);
    e_load(out, &got);
    e_match("after --db DB", &got, &e_many.want);
    unlink(out);
}

/* The control of a row with error NULL. NATIVE.md gives the exit and the
   code for a FILE that cannot be read and for an unknown TARGET. It gives
   no code for a fault in the text of FILE, so such a row has only the exit
   and the word langc. */
static void e_refused(const ECase *c, const EReply *plan)
{
    int missing = c->file == e_missing;
    const char *start = missing ? "langc: IO: "
                      : !strcmp(c->target, "nothing") ? "langc: PLAN_TARGET: " : "langc: ";
    e_check(plan->whole && plan->n[0] && plan->n[1], c->name, "control, plan refuses");
    e_check(plan->status == (missing ? 2 : 1), c->name, "control, exit of plan");
    e_check(!strncmp(plan->data[1], start, strlen(start)), c->name, "control, code of plan");
}

/* 4 to 7: one refused build. No new name stays, an old OUT keeps its bytes. */

static void e_fault(const EPlace *at, const ECase *c)
{
    static EReply r, plan;
    static ENames before[2], after[2];
    int pass;
    if (!c->error) {
        const char *words[4];
        words[0] = "plan";
        words[1] = c->file;
        words[2] = c->target;
        words[3] = NULL;
        e_run(e_langc, at, words, &plan);
        e_refused(c, &plan);
    }
    for (pass = 0; pass <= c->old; ++pass) {
        char name[160];
        snprintf(name, sizeof(name), "%s%s", c->name, pass ? ", old OUT" : "");
        if (pass)
            e_need(e_put(c->out, E_OLD, strlen(E_OLD)), "old OUT");
        e_list(e_outs, &before[0]);
        e_list(e_home, &before[1]);
        e_build(at, c->file, c->target, c->out, c->form, c->tool, &r);
        if (c->error) {
            /* Only the compiler can have text on stderr, and only `loud` has. */
            e_reply(&r, name, e_error(c->error), c->tool == e_loud ? e_loud_text : "", 1);
        } else {
            e_check(e_stream(&r, 0, plan.data[0]), name, "stdout as plan");
            e_check(e_stream(&r, 1, plan.data[1]), name, "stderr as plan");
            e_check(r.status == plan.status, name, "exit as plan");
        }
        e_list(e_outs, &after[0]);
        e_list(e_home, &after[1]);
        e_check(!strcmp(before[0].text, after[0].text) &&
                !strcmp(before[1].text, after[1].text), name, "same names");
        if (pass) {
            e_check(e_is_old(c->out), name, "old bytes");
            unlink(c->out);
        }
    }
}

static void e_faults(void)
{
    static ENames kept;
    const char *file = e_many.file, *all = e_many.plan.target, *tcc = "--tcc", *c99 = "--c99";
    const char *out = e_join(e_outs, "refused"), *lost = e_join(e_outs, "none/refused");
    const char *folder = e_join(e_outs, "folder");
    const char *plain = e_join(e_fakes, "plain"), *fail = e_join(e_fakes, "fail");
    const char *crash = e_join(e_fakes, "crash"), *no = e_join(e_fakes, "exit1");
    const char *absent = "/nonexistent/kiln-s10/cc";
    EPlace bare = {e_home, e_bare, NULL, 022}, sys = {e_home, e_sys, NULL, 022};
    unsigned i;
    ECase list[] = {
        {"refusal: type error, c99", e_bad, "all", out, c99, NULL, NULL, 1},
        {"refusal: type error, runner", e_bad, "all", out, tcc, e_tcc, NULL, 1},
        {"refusal: syntax error, c99", e_broken, "all", out, c99, NULL, NULL, 1},
        {"refusal: no FILE, c99", e_missing, "all", out, c99, NULL, NULL, 1},
        {"refusal: PLAN_TARGET, c99", file, "nothing", out, c99, NULL, NULL, 1},
        {"refusal: PLAN_TARGET, runner", file, "nothing", out, tcc, e_tcc, NULL, 1},
        {"start: name not in PATH", file, all, out, tcc, "nocc", "COMPILER_START", 1},
        {"start: tcc not in PATH", file, all, out, NULL, NULL, "COMPILER_START", 1},
        {"start: no such path", file, all, out, tcc, absent, "COMPILER_START", 1},
        {"start: not executable", file, all, out, tcc, plain, "COMPILER_START", 1},
        {"start: name not executable", file, all, out, tcc, "plain", "COMPILER_START", 1},
        {"start: a folder", file, all, out, tcc, e_empty, "COMPILER_START", 1},
        {"exit: 1", file, all, out, tcc, no, "COMPILER_EXIT", 1},
        {"exit: 1 after a write", file, all, out, tcc, fail, "COMPILER_EXIT", 1},
        {"exit: signal after a write", file, all, out, tcc, crash, "COMPILER_EXIT", 1},
        {"exit: 1 with text", file, all, out, tcc, e_loud, "COMPILER_EXIT", 1},
        {"exit: 127 after a write", file, all, out, tcc, e_join(e_fakes, "lost"),
         "COMPILER_EXIT", 1},
        {"write: no folder, c99", file, all, lost, c99, NULL, "OUT_WRITE", 0},
        {"write: no folder, runner", file, all, lost, tcc, e_tcc, "OUT_WRITE", 0},
        {"write: no compiler output", file, all, out, tcc, e_join(e_fakes, "exit0"),
         "OUT_WRITE", 1},
        {"write: OUT is a folder, c99", file, all, folder, c99, NULL, "OUT_WRITE", 0},
        {"order: FILE, compiler", e_bad, "all", out, tcc, "nocc", NULL, 1},
        {"order: TARGET, compiler", file, "nothing", out, tcc, "nocc", NULL, 1},
        {"order: compiler, OUT", file, all, lost, tcc, "nocc", "COMPILER_START", 0},
        {"order: OUT, compiler exit", file, all, lost, tcc, no, "OUT_WRITE", 0}
    };
    ECase real = {"write: OUT is a folder, runner", NULL, NULL, NULL, NULL, NULL,
                  "OUT_WRITE", 0};
    e_need(!mkdir(folder, 0755) && e_put(e_join(folder, "keep"), "", 0), "OUT folder");
    for (i = 0; i < sizeof(list) / sizeof(list[0]); ++i)
        e_fault(&bare, &list[i]);
    real.file = file;
    real.target = all;
    real.out = folder;
    real.form = tcc;
    real.tool = e_tcc;
    e_fault(&sys, &real);
    e_list(folder, &kept);
    e_check(!strcmp(kept.text, "keep\n"), "write: OUT is a folder", "the folder is the same");
}

/* 8: the compiler by name, by the default name, by a relative path and with
   the other forms of PATH. OUT has old content, and for the relative path
   OUT is relative also. */
static void e_lookup(void)
{
    static const char *const name[] = {
        "lookup: mycc in PATH", "lookup: tcc in PATH", "lookup: ./bin/mycc",
        "lookup: relative entry", "lookup: empty first entry",
        "lookup: empty middle entry", "lookup: empty last entry",
        "lookup: a file that is not executable is skipped", "lookup: a folder is skipped"
    };
    static EReply r;
    static ENames before[2], after[2];
    const char *bin = e_join(e_home, "bin"), *path[9];
    unsigned i;
    path[0] = e_named;
    path[1] = e_deft;
    path[2] = e_sys;
    path[3] = e_glue("bin", ':', e_sys);
    path[4] = e_glue("", ':', e_sys);
    path[5] = e_glue(e_empty, ':', path[4]);
    path[6] = e_glue(e_sys, ':', "");
    path[7] = e_glue(e_skip[0], ':', e_named);
    path[8] = e_glue(e_skip[1], ':', e_named);
    for (i = 0; i < 9; ++i) {
        const char *out = e_join(i == 2 ? e_home : e_outs, "found");
        EPlace at = {NULL, NULL, NULL, 022};
        /* The folder bin has the only mycc that an empty entry can find. */
        at.dir = i > 3 && i < 7 ? bin : e_home;
        at.path = path[i];
        e_need(e_put(out, E_OLD, strlen(E_OLD)), "old OUT");
        e_list(e_outs, &before[0]);
        e_list(at.dir, &before[1]);
        e_build(&at, e_many.file, e_many.plan.target, i == 2 ? "found" : out,
                i == 1 ? NULL : "--tcc", i == 2 ? "./bin/mycc" : "mycc", &r);
        e_reply(&r, name[i], e_ready(e_many.plan.target, "runner"), "", 0);
        e_works(name[i], out, &e_many);
        e_list(e_outs, &after[0]);
        e_list(at.dir, &after[1]);
        e_check(!e_is_old(out) && !strcmp(before[0].text, after[0].text) &&
                !strcmp(before[1].text, after[1].text), name[i], "old OUT replaced");
        unlink(out);
    }
}

/* No PATH, and a compiler that is executable but cannot start. Where the
   name is `args`, a good compiler of that name writes a mark if it starts. */
static void e_starts(void)
{
    const char *file = e_many.file, *all = e_many.plan.target, *tcc = "--tcc";
    const char *out = e_join(e_outs, "refused"), *code = "COMPILER_START";
    const char *unfit = e_join(e_unfit[0], "args"), *lost = e_join(e_outs, "none/refused");
    const char *path[10];
    unsigned i;
    ECase list[] = {
        {"start: no PATH, default name", file, all, out, NULL, NULL, code, 1},
        {"start: no PATH, a name in /bin", file, all, out, tcc, "sh", code, 1},
        {"start: the name --c99", file, all, out, tcc, "--c99", code, 1},
        {"start: a path to a text", file, all, out, tcc, unfit, code, 1},
        {"start: no PATH, a name in the start folder", file, all, out, tcc, "args", code, 1},
        {"start: the first match is a text", file, all, out, tcc, "args", code, 1},
        {"start: the first match has no interpreter", file, all, out, tcc, "args", code, 1},
        {"start: PATH is empty, default name", file, all, out, NULL, NULL, code, 1},
        {"start: PATH is empty, a name in another folder", file, all, out, tcc, "args", code, 1},
        {"order: OUT, a compiler that cannot start", file, all, lost, tcc, unfit, "OUT_WRITE", 0}
    };
    path[0] = path[1] = path[4] = NULL;
    path[2] = path[3] = path[9] = e_bare;
    path[7] = path[8] = "";
    path[5] = e_glue(e_unfit[0], ':', e_fakes);
    path[6] = e_glue(e_unfit[1], ':', e_fakes);
    for (i = 0; i < sizeof(list) / sizeof(list[0]); ++i) {
        EPlace at = {NULL, NULL, NULL, 022};
        at.dir = i == 4 ? e_fakes : e_home;
        at.path = path[i];
        at.mark = e_mark;
        unlink(e_mark);
        e_fault(&at, &list[i]);
        if (i > 3)
            e_check(!e_kind(e_mark), list[i].name, "the good compiler does not start");
    }
}

/* OUT with the base name `.`, `..` or nothing. */
static void e_forms(void)
{
    static const char *const label[] = {".", "..", "DIR/.", "DIR/..", "FOLDER/", "MISSING/"};
    static ENames before[2], after[2];
    const char *file = e_many.file, *all = e_many.plan.target, *tcc = "--tcc", *c99 = "--c99";
    const char *kept = e_join(e_outs, "kept"), *keep = e_join(kept, "keep"), *out[6];
    EPlace at = {e_home, e_sys, NULL, 022};
    unsigned i;
    ECase order[] = {
        {"order: TARGET, OUT is ..", file, "nothing", "..", c99, NULL, NULL, 0},
        {"order: compiler, OUT is .", file, all, ".", tcc, "nocc", "COMPILER_START", 0},
        {"order: OUT is ., compiler exit", file, all, ".", tcc, e_join(e_fakes, "exit1"),
         "OUT_WRITE", 0}
    };
    e_need(!mkdir(kept, 0755) && e_put(keep, E_OLD, strlen(E_OLD)), "a folder with a file");
    out[0] = ".";
    out[1] = "..";
    out[2] = e_join(e_outs, ".");
    out[3] = e_join(e_outs, "..");
    out[4] = e_join(kept, "");
    out[5] = e_join(e_outs, "missing/");
    for (i = 0; i < 12; ++i) {
        char name[64];
        ECase c = {NULL, NULL, NULL, NULL, NULL, NULL, "OUT_WRITE", 0};
        snprintf(name, sizeof(name), "OUT form %s, %s", label[i / 2], i % 2 ? "runner" : "c99");
        c.name = name;
        c.file = file;
        c.target = all;
        c.out = out[i / 2];
        c.form = i % 2 ? tcc : c99;
        c.tool = i % 2 ? e_tcc : NULL;
        e_list(e_root, &before[0]);
        e_list(kept, &before[1]);
        e_fault(&at, &c);
        e_list(e_root, &after[0]);
        e_list(kept, &after[1]);
        e_check(!strcmp(before[0].text, after[0].text) &&
                !strcmp(before[1].text, after[1].text) && e_is_old(keep), name,
                "the folders are the same");
    }
    for (i = 0; i < sizeof(order) / sizeof(order[0]); ++i)
        e_fault(&at, &order[i]);
}

/* OUT is a link. A success replaces the link, a fault keeps it, and what
   the link points to does not change. */
static void e_links(void)
{
    static const char *const label[] = {"a file", "a folder", "nothing"};
    static const char *const result[] = {"c99", "runner", "compiler exit"};
    static EReply r;
    static EBlob got;
    static ENames before[3], after[3];
    const char *file = e_many.file, *all = e_many.plan.target, *aim[3];
    const char *out = e_join(e_outs, "link"), *folder = e_join(e_other, "linked");
    const char *keep = e_join(folder, "keep");
    EPlace at = {e_home, e_sys, NULL, 022};
    unsigned i, j;
    aim[0] = e_join(e_other, "linked-file");
    aim[1] = folder;
    aim[2] = e_join(e_other, "linked-nothing");
    e_need(!mkdir(folder, 0755), "a folder for a link");
    for (i = 0; i < 3; ++i)
        for (j = 0; j < 3; ++j) {
            char name[64];
            snprintf(name, sizeof(name), "OUT is a link to %s, %s", label[i], result[j]);
            unlink(aim[2]);
            e_need(e_put(aim[0], E_OLD, strlen(E_OLD)) && e_put(keep, E_OLD, strlen(E_OLD)) &&
                   !symlink(aim[i], out), "OUT as a link");
            e_list(e_outs, &before[0]);
            e_list(e_other, &before[1]);
            e_list(folder, &before[2]);
            e_build(&at, file, all, out, j ? "--tcc" : "--c99",
                    j ? j == 1 ? e_tcc : e_join(e_fakes, "exit1") : NULL, &r);
            if (j == 2)
                e_reply(&r, name, e_error("COMPILER_EXIT"), "", 1);
            else
                e_reply(&r, name, e_ready(all, result[j]), "", 0);
            e_check(e_kind(out) == (j == 2 ? S_IFLNK : S_IFREG), name,
                    j == 2 ? "the link stays" : "a file replaces the link");
            if (j == 0) {
                e_load(out, &got);
                e_match(name, &got, &e_many.want);
            }
            if (j == 1)
                e_works(name, out, &e_many);
            e_list(e_outs, &after[0]);
            e_list(e_other, &after[1]);
            e_list(folder, &after[2]);
            e_check(!strcmp(before[0].text, after[0].text), name, "same names");
            e_check(!strcmp(before[1].text, after[1].text) &&
                    !strcmp(before[2].text, after[2].text) && e_is_old(aim[0]) &&
                    e_is_old(keep), name, "the target of the link is the same");
            unlink(out);
        }
}

/* argv[0] and the environment of a compiler that is found from the start
   folder. A PATH that is an empty text has one entry, the start folder. */
static void e_called(void)
{
    static const char *const name[] = {"called: relative entry", "called: relative path",
                                       "called: PATH is empty"};
    static const char *const tool[] = {"args", "fakes/args", "args"};
    static const char *const path[] = {"\npath fakes\n", "\npath fakes\n", "\npath \n"};
    static EReply r;
    static EBlob mark, got;
    const char *out = e_join(e_outs, "called"), *good = e_join(e_fakes, "args");
    EPlace at = {e_root, "fakes", e_mark, 022};
    unsigned i;
    for (i = 0; i < 3; ++i) {
        char self[4096];
        const char *line;
        at.dir = i < 2 ? e_root : e_fakes;
        at.path = i < 2 ? "fakes" : "";
        unlink(e_mark);
        e_build(&at, e_many.file, e_many.plan.target, out, "--tcc", tool[i], &r);
        e_reply(&r, name[i], e_ready(e_many.plan.target, "runner"), "false out\nfalse err\n", 0);
        e_load(e_mark, &mark);
        line = strstr(mark.data, "\nself ");
        line = line ? line + 6 : "";
        snprintf(self, sizeof(self), "%.*s", (int)strcspn(line, "\n"), line);
        e_check(self[0] == '/' && e_twin(self, good), name[i], "argv[0] is an absolute path");
        e_check(strstr(mark.data, path[i]) != NULL, name[i], "PATH passes unchanged");
        e_load(out, &got);
        e_check(got.ok && got.n == 5 && !memcmp(got.data, "made\n", 5), name[i], "OUT");
        unlink(out);
    }
}

/* 9: arguments, folder, stdin and streams of the compiler. */
static void e_child(void)
{
    static const char name[] = "child";
    static const char args[] = "arg -std=c99\narg -Wall\narg -Werror\narg kiln-native.c\n"
                               "arg -o\narg out/child\nnames\n";
    static EReply r;
    static EBlob mark, got;
    static ENames before, after;
    EPlace at = {e_home, e_bare, e_mark, 022};
    const char *out = e_join(e_outs, "child"), *copy = e_glue(e_mark, '.', "c"), *cwd;
    size_t n = strlen(e_outs);
    int near;
    unlink(e_mark);
    unlink(copy);
    e_list(e_outs, &before);
    e_build(&at, e_many.file, e_many.plan.target, out, "--tcc", e_join(e_fakes, "args"), &r);
    e_reply(&r, name, e_ready(e_many.plan.target, "runner"), "false out\nfalse err\n", 0);
    e_load(e_mark, &mark);
    e_check(mark.ok && !strncmp(mark.data, args, strlen(args)), name, "exact arguments");
    e_check(strstr(mark.data, "\nnames\nkiln-native.c\nout\nstdin ") != NULL, name,
            "names in the work folder");
    e_check(strstr(mark.data, "\nstdin end\n") != NULL, name, "stdin is at its end");
    cwd = strstr(mark.data, "\ncwd ");
    near = cwd && !strncmp(cwd + 5, e_outs, n) && cwd[5 + n] == '/' &&
           cwd[6 + n] != '\n' && !strchr(cwd + 6 + n, '/');
    e_check(near, name, "the work folder is next to OUT");
    e_load(copy, &got);
    e_match("child source", &got, &e_many.want);
    e_load(out, &got);
    e_check(got.ok && got.n == 5 && !memcmp(got.data, "made\n", 5), name, "OUT");
    unlink(out);
    e_list(e_outs, &after);
    e_check(got.ok && !strcmp(before.text, after.text), name, "only OUT is new");
}

/* A pid is gone only with ESRCH. EPERM shows a process. */
static int e_lives(pid_t pid)
{
    return pid > 0 && (!kill(pid, 0) || errno != ESRCH);
}

/* An orphan stays until init takes its status, so wait with a limit. After
   the limit, kill what is left. */
static int e_ends(pid_t pid)
{
    unsigned i;
    for (i = 0; i < E_WAITS / 4 && e_lives(pid); ++i)
        e_nap();
    if (e_lives(pid)) {
        kill(pid, SIGKILL);
        return 0;
    }
    return pid > 0;
}

/* The compiler and its child, from the mark. The mark is complete when it
   ends in a newline. */
static int e_pids(pid_t *pid)
{
    char text[64];
    size_t n;
    long a, b;
    if (!e_read(e_mark, text, sizeof(text), &n) || !n || text[n - 1] != '\n' ||
        sscanf(text, "%ld %ld", &a, &b) != 2 || a <= 0 || b <= 0)
        return 0;
    pid[0] = (pid_t)a;
    pid[1] = (pid_t)b;
    return 1;
}

/* 10: SIGINT to langc only, while the compiler and its child wait. */
static void e_interrupt(void)
{
    static const char name[] = "interrupt";
    static EReply r;
    static ENames before, after;
    const char *words[8], *out = e_join(e_outs, "stopped");
    EPlace at = {e_home, e_bare, e_mark, 022};
    char part[64];
    unsigned i;
    int status = 0, gone = 0, ready = 0, alive[2], dead[2];
    pid_t pid, child[2] = {0, 0};
    unlink(e_mark);
    e_need(e_put(out, E_OLD, strlen(E_OLD)), "old OUT");
    e_list(e_outs, &before);
    e_words(words, e_many.file, e_many.plan.target, out, "--tcc", e_join(e_fakes, "slow"));
    pid = e_start(e_langc, &at, words);
    e_need(pid > 0, "fork");
    for (i = 0; i < E_WAITS && !ready && !gone; ++i) {
        ready = e_pids(child);
        gone = !ready && waitpid(pid, &status, WNOHANG) == pid;
        if (!ready && !gone)
            e_nap();
    }
    for (i = 0; i < 2; ++i)
        alive[i] = e_lives(child[i]);
    if (!gone)
        kill(pid, SIGINT);
    e_take(gone ? e_status(status) : e_reap(pid), &r);
    for (i = 0; i < 2; ++i)
        dead[i] = e_ends(child[i]);
    e_check(alive[0], name, "the compiler starts");
    e_check(alive[1], name, "its child starts");
    snprintf(part, sizeof(part), "exit %d, not 130", r.status);
    e_check(r.status == 130, name, part);
    e_check(e_stream(&r, 0, ""), name, "stdout is empty");
    e_check(dead[0], name, "the compiler is gone");
    e_check(dead[1], name, "its child is gone");
    e_list(e_outs, &after);
    e_check(!strcmp(before.text, after.text), name, "same names");
    e_check(e_is_old(out), name, "old bytes");
    unlink(out);
}

/* 11: the source does not depend on the folder or on a name. */

static int e_holds(const EBlob *b, const char *text)
{
    size_t n = strlen(text), i;
    int found = 0;
    for (i = 0; !found && i + n <= b->n; ++i)
        found = !memcmp(b->data + i, text, n);
    return found;
}

static void e_folders(void)
{
    static const char *const name[] = {"folders: absolute FILE", "folders: relative FILE",
                                       "folders: FILE in the folder"};
    static EBlob got[3];
    static EReply r;
    static ENames before[2], after[2];
    const char *base = strrchr(e_many.file, '/') + 1;
    const char *dir[3], *file[3], *out[3], *made[3];
    unsigned i;
    dir[0] = e_home;
    dir[1] = e_other;
    dir[2] = e_plans;
    file[0] = e_many.file;
    file[1] = e_join("../plans", base);
    file[2] = base;
    out[0] = made[0] = e_join(e_outs, "name-one.c");
    out[1] = "name-two.c";
    made[1] = e_join(e_other, out[1]);
    out[2] = "../outs/name-three.c";
    made[2] = e_join(e_outs, "name-three.c");
    for (i = 0; i < 3; ++i) {
        EPlace at = {NULL, NULL, NULL, 022};
        at.dir = dir[i];
        at.path = e_bare;
        e_list(dir[i], &before[0]);
        e_list(e_outs, &before[1]);
        e_build(&at, file[i], e_many.plan.target, out[i], "--c99", NULL, &r);
        e_reply(&r, name[i], e_ready(e_many.plan.target, "c99"), "", 0);
        e_load(made[i], &got[i]);
        e_match(name[i], &got[i], &e_many.want);
        e_check(e_same(&got[0], &got[i]), name[i], "same bytes as the first");
        e_check(e_holds(&got[i], "native_main") && !e_holds(&got[i], e_root) &&
                !e_holds(&got[i], base) && !e_holds(&got[i], "name-"), name[i],
                "no folder and no file name in the source");
        unlink(made[i]);
        e_list(dir[i], &after[0]);
        e_list(e_outs, &after[1]);
        e_check(got[i].ok && !strcmp(before[0].text, after[0].text) &&
                !strcmp(before[1].text, after[1].text), name[i], "only OUT is new");
    }
}

/* The folder of the test. */

static const char *e_folder(const char *name)
{
    const char *path = e_join(e_root, name);
    e_need(!mkdir(path, 0755), name);
    return path;
}

/* 12: the source does not depend on the origin of the rules. The rules of
   `many` are in the module Parts and its target is in a caller. BUILD.md
   gives each slot the spelling of its reference in the caller. So short
   names and the aliases of pins give the table of the direct file, and
   qualified names change only the names in the table. */

static const char *e_store, *e_db;
static EReply e_direct;

/* [--db DB] and two or three words. */
static void e_verb(const EPlace *at, const char *db, const char *verb, const char *a,
                   const char *b, EReply *r)
{
    const char *words[6], **w = words;
    if (db) {
        *w++ = "--db";
        *w++ = db;
    }
    w[0] = verb;
    w[1] = a;
    w[2] = b;
    w[3] = NULL;
    e_run(e_langc, at, words, r);
}

static void e_accept(const char *name, const EReply *r)
{
    char part[320];
    snprintf(part, sizeof(part), "accepted, exit %d, stderr %.*s", r->status,
             (int)(r->n[1] < 200 ? r->n[1] : 200), r->data[1]);
    e_check(r->whole && r->n[0] && !r->n[1] && !r->status, name, part);
}

/* Plan, then build FILE from the folder DIR. db NULL: no --db. */
static void e_form(const char *name, const char *dir, const char *file, const char *db,
                   const EPlan *want)
{
    static EReply r;
    static EBlob got, base[2];
    static ENames before[3], after[3];
    const char *target = e_many.plan.target, *out = e_join(e_outs, "stored.c");
    const char *list[3], *words[10];
    EPlace at = {NULL, NULL, NULL, 022};
    unsigned i;
    at.dir = list[0] = dir;
    at.path = e_bare;
    list[1] = e_outs;
    list[2] = e_store;
    for (i = 0; i < 3; ++i)
        e_list(list[i], &before[i]);
    e_load(e_db, &base[0]);
    e_verb(&at, db, "plan", file, target, &r);
    e_accept(name, &r);
    if (want == &e_many)
        e_check(e_stream(&r, 0, e_direct.data[0]), name, "the plan of the direct file");
    words[0] = "--db";
    words[1] = db;
    e_words(words + (db ? 2 : 0), file, target, out, "--c99", NULL);
    e_run(e_langc, &at, words, &r);
    e_reply(&r, name, e_ready(target, "c99"), "", 0);
    e_load(out, &got);
    e_match(name, &got, &want->want);
    e_check(e_holds(&got, "native_main") && !e_holds(&got, e_root) &&
            !e_holds(&got, strrchr(file, '/') + 1) && !e_holds(&got, "Parts.kiln") &&
            !e_holds(&got, "parts.db") && !e_holds(&got, "stored.c"), name,
            "no folder and no file name in the source");
    unlink(out);
    for (i = 0; i < 3; ++i) {
        e_list(list[i], &after[i]);
        e_check(got.ok && !strcmp(before[i].text, after[i].text), name, "only OUT is new");
    }
    e_load(e_db, &base[1]);
    e_check(e_same(&base[0], &base[1]), name, "same bytes in the database");
}

/* `many` with a prefix on each rule name and another stdout limit in `bare`,
   which is the settings of left and right only. */
static void e_variant(EPlan *p, const char *prefix, unsigned cap)
{
    char name[64];
    unsigned i;
    e_many_plan(&p->plan);
    for (i = 0; i < p->plan.graph.count; ++i) {
        snprintf(name, sizeof(name), "%s%s", prefix, p->plan.name[i]);
        strcpy(p->plan.name[i], name);
    }
    p->plan.graph.rule[1].cmd.stdout_cap = cap;
    p->plan.graph.rule[2].cmd.stdout_cap = cap;
    e_expect(p);
}

/* The module, with the stdout limit 101 or 111 in `bare`. */
static const char *e_parts(const char *dir, int newer)
{
    static const char old[] = "limits 1 101 201", next[] = "limits 1 111 201";
    static char text[8192];
    const char *path = e_join(dir, "Parts.kiln");
    char *at;
    snprintf(text, sizeof(text), "%s%s", e_head, E_RULES);
    at = strstr(text, old);
    e_need(at && !strstr(at + 1, old), "one place with the limits");
    memcpy(at, newer ? next : old, sizeof(old) - 1);
    e_need(e_put(path, text, strlen(text)), "Parts.kiln");
    return path;
}

static const char *e_caller(const char *dir, const char *name, const char *import,
                            const char *target)
{
    static char text[1024];
    const char *path = e_join(dir, name);
    snprintf(text, sizeof(text), "%s%s", import, target);
    e_need(e_put(path, text, strlen(text)), name);
    return path;
}

/* One import by hash for each rule. STORE.md gives the reply of the query. */
static void e_pins(const EPlace *at, char *text, size_t cap)
{
    static const char *const rule[] = {"base", "left", "right", "link"};
    static EReply r;
    char name[32], want[256], hash[HASH_LEN + 1];
    size_t used = 0, head;
    unsigned i;
    for (i = 0; i < 4; ++i) {
        snprintf(name, sizeof(name), "Parts.%s", rule[i]);
        head = (size_t)snprintf(want, sizeof(want),
                                "{\"query\":\"name\",\"rows\":[[\"%s\",\"", name);
        e_verb(at, e_db, "query", "name", name, &r);
        e_need(r.n[0] > head + HASH_LEN, "a hash from the store");
        memcpy(hash, r.data[0] + head, HASH_LEN);
        hash[HASH_LEN] = 0;
        e_check(strspn(hash, "0123456789abcdef") == HASH_LEN, name, "a hash");
        snprintf(want + head, sizeof(want) - head, "%s\"]]}\n", hash);
        e_reply(&r, name, want, "", 0);
        used += (size_t)snprintf(text + used, cap - used, "import #%s as %s\n", hash, rule[i]);
    }
}

static void e_stored(void)
{
    static const char plain[] = E_TARGET("base", "left", "right", "link");
    static const char dotted[] =
        E_TARGET("Parts.base", "Parts.left", "Parts.right", "Parts.link");
    static EPlan full, newer;
    static EReply r;
    char pins[512];
    const char *lib = e_folder("lib"), *far = e_folder("far"), *parts = e_parts(lib, 0);
    const char *file, *live, *pinned;
    EPlace at = {e_home, e_bare, NULL, 022};
    e_store = e_folder("store");
    e_db = e_join(e_store, "parts.db");
    e_variant(&full, "Parts.", 101);
    e_variant(&newer, "", 111);
    e_check(!e_same(&full.want, &e_many.want) && !e_same(&newer.want, &e_many.want),
            "stored: control", "other names and other limits give other bytes");
    e_verb(&at, NULL, "plan", e_many.file, e_many.plan.target, &e_direct);
    e_accept("stored: plan of the direct file", &e_direct);
    e_verb(&at, e_db, "add", parts, NULL, &r);
    e_accept("stored: add", &r);
    e_pins(&at, pins, sizeof(pins));
    file = e_caller(lib, "UseFile.kiln", "import \"Parts.kiln\"\n", plain);
    live = e_caller(lib, "UseLive.kiln", "import Parts\n", plain);
    pinned = e_caller(lib, "UsePins.kiln", pins, plain);
    e_caller(far, "UseFar.kiln", "import \"../lib/Parts.kiln\"\n", plain);
    e_form("stored: file", e_home, file, NULL, &e_many);
    e_form("stored: file with a selection", e_home,
           e_caller(lib, "UseSome.kiln", "import \"Parts.kiln\" (base, left, right, link)\n",
                    plain), NULL, &e_many);
    e_form("stored: module", e_home, live, e_db, &e_many);
    e_form("stored: pins", e_home, pinned, e_db, &e_many);
    e_form("stored: file from another folder", e_other, "../far/UseFar.kiln", NULL, &e_many);
    e_form("stored: file, qualified names", e_home,
           e_caller(lib, "FullFile.kiln", "import \"Parts.kiln\"\n", dotted), NULL, &full);
    e_form("stored: module, qualified names", e_home,
           e_caller(lib, "FullLive.kiln", "import Parts\n", dotted), e_db, &full);
    /* A change of the module: a live import follows it, a pin does not. */
    e_parts(lib, 1);
    e_form("stored: module before the update", e_home, live, e_db, &e_many);
    e_verb(&at, e_db, "update", parts, NULL, &r);
    e_accept("stored: update", &r);
    e_form("stored: module after the update", e_home, live, e_db, &newer);
    e_form("stored: pins after the update", e_home, pinned, e_db, &e_many);
    e_form("stored: file after the change", e_home, file, NULL, &newer);
}

static const char *e_plan_file(const char *name, const char *text)
{
    const char *path = e_join(e_plans, name);
    e_need(e_put(path, text, strlen(text)), name);
    return path;
}

/* The target name of the alias plan is as long as necessary for a table
   that ends in a full line of 12 bytes. */
static void e_fixtures(void)
{
    static char text[8192], target[32] = "both";
    e_many_plan(&e_many.plan);
    e_expect(&e_many);
    snprintf(text, sizeof(text), "%s%s", e_head, e_many_text);
    e_many.file = e_plan_file("plan-many.kiln", text);
    e_many.where = "source/src/comment.c";
    e_many.slots = "[[\"base\",0],[\"left\",1],[\"right\",2],[\"link\",3]]";
    e_many.reach = "[1,3]";
    e_alias_plan(&e_alias.plan, target);
    want_plan(&e_alias.table, &e_alias.plan);
    while (e_alias.table.count % 12) {
        strcat(target, "x");
        want_plan(&e_alias.table, &e_alias.plan);
    }
    e_expect(&e_alias);
    snprintf(text, sizeof(text),
             "%srule other : Rule := action baseCmd (cons (output x) (cons (output w) nil))\n"
             "target %s : Graph 2 1 := graph 1 (cons base (cons other nil))\n", e_head, target);
    e_alias.file = e_plan_file("plan-alias.kiln", text);
    e_alias.where = "output/obj/a.d";
    e_alias.slots = "[[\"base\",0],[\"other\",0]]";
    e_alias.reach = "[]";
    e_kinds_plan(&e_kinds.plan);
    e_expect(&e_kinds);
    snprintf(text, sizeof(text), "%s%s", e_head, e_kinds_text);
    e_kinds.file = e_plan_file("plan-kinds.kiln", text);
    e_kinds.where = "source/src/seed.c";
    e_kinds.slots = "[[\"every\",0]]";
    e_kinds.reach = "[0]";
    e_bad = e_plan_file("plan-bad.kiln", "def broken : Digest := nowhere\n");
    e_broken = e_plan_file("plan-broken.kiln", "def := \n");
}

/* Folders for the search. The name mycc is a file that is not executable in
   e_skip[0], and a folder in e_skip[1]. The name args is executable but
   cannot start in e_unfit. */
static void e_traps(void)
{
    static const char *const text[] = {"not a program", "#!/nonexistent/kiln-s10/sh\n"};
    unsigned i;
    e_skip[0] = e_folder("skip-file");
    e_skip[1] = e_folder("skip-folder");
    e_unfit[0] = e_folder("unfit-text");
    e_unfit[1] = e_folder("unfit-script");
    e_need(e_put(e_join(e_skip[0], "mycc"), "plain\n", 6) &&
           !mkdir(e_join(e_skip[1], "mycc"), 0755), "names to skip");
    for (i = 0; i < 2; ++i) {
        const char *path = e_join(e_unfit[i], "args");
        e_need(e_put(path, text[i], strlen(text[i])) && !chmod(path, 0755), "unfit programs");
    }
}

static void e_setup(char **argv)
{
    static const char *const fakes[] = {"args", "slow", "crash", "fail", "loud", "lost",
                                        "exit1", "exit0"};
    static char self[4096], work[4096], made[4352];
    const char *io, *deft, *named, *bin;
    unsigned i;
    e_need(strchr(argv[0], '/') && realpath(argv[0], self), "the path of this program");
    e_need(argv[1][0] == '/' && argv[2][0] == '/', "absolute LANGC and TCC");
    e_need(realpath(argv[4], work) != NULL, "WORK");
    snprintf(made, sizeof(made), "%s/emit-XXXXXX", work);
    e_need(mkdtemp(made) != NULL, "a new folder in WORK");
    e_langc = argv[1];
    e_tcc = argv[2];
    e_root = made;
    e_load(argv[3], &e_core);
    e_need(e_core.ok && e_core.n, "CORE");
    io = e_folder("io");
    e_home = e_folder("home");
    e_plans = e_folder("plans");
    e_outs = e_folder("outs");
    e_other = e_folder("other");
    e_empty = e_folder("empty");
    e_fakes = e_folder("fakes");
    deft = e_folder("deft");
    named = e_folder("named");
    bin = e_folder("home/bin");
    e_in = e_join(io, "in");
    e_out = e_join(io, "out");
    e_err = e_join(io, "err");
    e_mark = e_join(io, "mark");
    e_need(e_put(e_in, "input\n", 6), "stdin");
    e_need(!symlink(e_tcc, e_join(deft, "tcc")) && !symlink(e_tcc, e_join(named, "mycc")) &&
           !symlink(e_tcc, e_join(bin, "mycc")), "links to TCC");
    for (i = 0; i < sizeof(fakes) / sizeof(fakes[0]); ++i)
        e_need(!symlink(self, e_join(e_fakes, fakes[i])), "links to this program");
    e_need(e_put(e_join(e_fakes, "plain"), "plain\n", 6), "a plain file");
    e_need(!access("/bin/sh", X_OK), "the program /bin/sh");
    e_sys = "/usr/bin:/bin";
    e_bare = e_glue(e_empty, ':', e_fakes);
    e_deft = e_glue(deft, ':', e_sys);
    e_named = e_glue(e_glue(e_empty, ':', named), ':', e_sys);
    e_missing = e_join(e_plans, "missing.kiln");
    e_loud = e_join(e_fakes, "loud");
    e_traps();
    e_fixtures();
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "-std=c99"))
        return e_fake(argc, argv);
    if (argc != 5) {
        fputs("usage: emit-test LANGC TCC CORE WORK\n", stderr);
        return 2;
    }
    e_setup(argv);
    e_check(e_many.table.count % 12 && !(e_alias.table.count % 12), "control",
            "one table ends in a full line, one does not");
    e_control(&e_many, "control: expected diamond");
    e_control(&e_alias, "control: expected alias");
    e_control(&e_kinds, "control: expected kinds");
    e_fit();
    e_exact(&e_many, "diamond");
    e_exact(&e_alias, "alias");
    e_exact(&e_kinds, "kinds");
    e_spellings();
    e_usage();
    e_faults();
    e_starts();
    e_forms();
    e_links();
    e_lookup();
    e_called();
    e_child();
    e_interrupt();
    e_folders();
    e_stored();
    if (!e_failed)
        e_need(!nftw(e_root, e_drop, 16, FTW_DEPTH | FTW_PHYS), "removal of the folder");
    printf("%u checks, %u failed\n", e_checks, e_failed);
    return e_failed != 0;
}
