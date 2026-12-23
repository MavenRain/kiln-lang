/* langc and a compiled runner, on equal start trees.
   Usage: pair-test LANGC TCC WORK. LANGC and TCC are absolute paths, WORK
   is an existing folder. The test makes one new folder in WORK and removes
   it when all checks pass.

   Each step runs the same OP, OPTIONS and LOC two times: langc in tree A,
   the runner in tree B. A reply or a record could hold the absolute root
   path. Thus each tree is renamed to the same path ROOT for its run, one
   after the other, and then renamed back. After each step the test compares
   stdout, stderr, the exit code and the two whole trees with the store:
   names, kinds, permission bits, sizes and bytes. It does not compare
   times, inode numbers or the size of a folder.

   These expected values are written by hand. Each step has an exit code and
   a part of stdout, and stderr must be empty. For an unknown LOC and for a
   usage error, the replies of the two programs differ. There, the whole
   stdout and stderr of each program are written by hand. After some steps,
   p_has and p_diamond examine named files under output/obj in each tree:
   the file has the bytes written by hand, or it is not there.

   All other data is only compared between langc and the runner: the rest of
   stdout, and all other names, permission bits and bytes in the two trees.
   This includes the store under output/.kiln. No check knows the correct
   bytes of the store. Thus two equal wrong stores can pass if the replies
   and the output files are correct. After a query, each tree must also be
   the same as before the query.

   When argv[0] is /tools/cc, this program is the tool of the plans (p_tool).

   Controls that must fail: -DPAIR_TREE_FAULT changes one byte of the store
   in tree B before one comparison. -DPAIR_REPLY_FAULT changes one byte of
   one runner reply. -DPAIR_PLAN_FAULT makes the runners from another plan. */
#define _GNU_SOURCE
#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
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
#include "../../src/fs.h"

#define P_TOOL "/tools/cc"
#define P_COLD "cold build"

enum { P_TEXT = 65536, P_PATH = 1200, P_NAMES = 2048, P_NAME = 256, P_ARGS = 16 };
/* 24000 waits of 5 ms or more: the limit of each wait is about 120 s. */
enum { P_WAITS = 24000, P_LOST = -1000 };
/* How the two replies are permitted to differ. */
enum { P_SAME, P_LOC, P_USAGE };
enum { P_FULL, P_WIDE, P_BACK, P_FORK, P_GONE, P_NONE, P_MORE, P_PLANS };

typedef struct { int status; size_t n[2]; char data[2][P_TEXT]; } PReply;
typedef struct { size_t n; char path[P_NAMES][P_NAME]; } PNames;
typedef struct {
    const char *name;
    int plan;
    const char *op;
    const char *const *opts;
    const char *loc;
    int code;
    const char *out;
    int differ;
} PStep;

static const char *const p_target[P_PLANS] = {
    "all", "wide", "back", "fork", "gone", "none", "more"
};
static const char *const p_plain[] = {NULL};
static const char *const p_force[] = {"--force", NULL};
static const char *const p_twice[] = {"--force", "--check-det", NULL};
static const char *const p_keep[] = {"--keep-going", NULL};
static const char *const p_events[] = {"--events", NULL};
static const char *const p_order[] = {"--events", "--force", NULL};
static const char *const p_fast[] = {"--fast", NULL};

static const char p_langc_usage[] =
    "usage: langc [--db DB] --root DIR OP [OPTIONS] FILE NAME [LOC]\n";
static const char p_runner_usage[] =
    "usage: runner --root DIR dry-run|build|explain|impact [OPTIONS] [LOC]\n";
static const char p_loc_out[] = "{\"schema\":\"kiln-native-v1\",\"error\":\"PLAN_LOC\"}\n";
static const char p_loc_err[] =
    "langc: PLAN_LOC: 0:0: unknown location; "
    "give a location of the selected graph\n";

/* The digest of the tool, then the value of LANG. */
static const char p_plan_text[] =
    "def src : Root := sourceRoot \"src\"\n"
    "def out : Root := outputRoot \"obj\"\n"
    "def seed : Loc src := loc src \"seed.c\"\n"
    "def text : Loc src := loc src \"comment.c\"\n"
    "def lost : Loc src := loc src \"gone.c\"\n"
    "def x : Loc out := loc out \"a.o\"\n"
    "def y : Loc out := loc out \"b.o\"\n"
    "def z : Loc out := loc out \"c.o\"\n"
    "def bin : Loc out := loc out \"app\"\n"
    "def v : Loc out := loc out \"bad.o\"\n"
    "def h : Digest := digest \"%s\"\n"
    "tool cc : Tool := program \"" P_TOOL "\" h true\n"
    "def opts : Settings := settings (loc out \"work\") (limits 30 1024 512) "
    "(cons (binding \"LANG\" \"%s\") nil)\n"
    "rule a : Rule := action (command cc opts (cons (literal \"a\") "
    "(cons (readArg seed) (cons (writeArg x) nil)))) (cons (output x) nil)\n"
    "rule b : Rule := action (command cc opts (cons (literal \"b\") (cons (readArg x) "
    "(cons (readArg text) (cons (writeArg y) nil))))) (cons (output y) nil)\n"
    "rule c : Rule := action (command cc opts (cons (literal \"c\") "
    "(cons (readArg x) (cons (writeArg z) nil)))) (cons (output z) nil)\n"
    "rule d : Rule := action (command cc opts (cons (literal \"d\") (cons (readArg y) "
    "(cons (readArg z) (cons (writeArg bin) nil))))) (cons (output bin) nil)\n"
    "rule bad : Rule := action (command cc opts (cons (literal \"bad\") "
    "(cons (readArg seed) (cons (writeArg v) nil)))) (cons (output v) nil)\n"
    "rule noSource : Rule := action (command cc opts (cons (literal \"g\") "
    "(cons (readArg lost) (cons (writeArg v) nil)))) (cons (output v) nil)\n"
    "rule noOutput : Rule := action (command cc opts (cons (literal \"none\") "
    "(cons (readArg seed) (cons (writeArg v) nil)))) (cons (output v) nil)\n"
    "rule tooMany : Rule := action (command cc opts (cons (literal \"more\") "
    "(cons (readArg seed) (cons (writeArg v) nil)))) (cons (output v) nil)\n"
    "target all : Graph 4 1 := graph 1 (cons a (cons b (cons c (cons d nil))))\n"
    "target wide : Graph 4 2 := graph 2 (cons a (cons b (cons c (cons d nil))))\n"
    "target back : Graph 4 1 := graph 1 (cons a (cons c (cons b (cons d nil))))\n"
    "target fork : Graph 2 1 := graph 1 (cons bad (cons a nil))\n"
    "target gone : Graph 1 1 := graph 1 (cons noSource nil)\n"
    "target none : Graph 1 1 := graph 1 (cons noOutput nil)\n"
    "target more : Graph 1 1 := graph 1 (cons tooMany nil)\n";

static unsigned p_checks, p_failed, p_steps, p_starts[2], p_compiles;
static int p_crossed;
static const char *p_langc, *p_tcc, *p_self;
static char p_home[P_PATH], p_root[P_PATH], p_side[2][P_PATH], p_absent[P_PATH];
static char p_file[P_PATH], p_runner[P_PLANS][P_PATH], p_stream[2][P_PATH];
static PNames p_names[2];
static PNames *p_list;
static size_t p_skip;

static void p_need(int ok, const char *what)
{
    if (ok)
        return;
    fprintf(stderr, "pair-test: cannot continue: %s: %s\n", what, strerror(errno));
    exit(2);
}

static int p_check(int ok, const char *name, const char *part)
{
    ++p_checks;
    if (!ok) {
        ++p_failed;
        printf("FAIL %s: %s\n", name, part);
    }
    return ok;
}

static void p_join(char *path, const char *dir, const char *name)
{
    int n = snprintf(path, P_PATH, "%s/%s", dir, name);
    p_need(n > 0 && n < P_PATH, "path length");
}

/* The tool. Its output is the literal word, then all inputs in brackets. */

static int p_copy_in(FILE *out, const char *path)
{
    FILE *in = fopen(path, "rb");
    int c;
    if (!in)
        return 0;
    while ((c = fgetc(in)) != EOF)
        fputc(c, out);
    return !fclose(in);
}

static int p_tool(int argc, char **argv)
{
    char extra[P_PATH];
    const char *word = "", *path = NULL;
    FILE *out;
    int i, ok = 1;
    for (i = 1; i < argc; ++i) {
        if (strstr(argv[i], "/out/"))
            path = argv[i];
        else if (!strstr(argv[i], "/in/"))
            word = argv[i];
    }
    if (!strcmp(word, "bad")) {
        fputs("no luck", stderr);
        return 3;
    }
    if (!strcmp(word, "none"))
        return 0;
    if (!path || !(out = fopen(path, "wb")))
        return 4;
    fprintf(out, "%s(", word);
    for (i = 1; i < argc; ++i)
        if (strstr(argv[i], "/in/"))
            ok &= p_copy_in(out, argv[i]);
    fputc(')', out);
    if (fclose(out) || !ok)
        return 5;
    if (strcmp(word, "more"))
        return 0;
    snprintf(extra, sizeof(extra), "%s.more", path);
    out = fopen(extra, "wb");
    return !out || fclose(out) ? 6 : 0;
}

/* Files and trees. */

static void p_put(const char *dir, const char *name, const void *data, size_t n,
                  mode_t mode, time_t when)
{
    char path[P_PATH];
    struct timespec at[2];
    FILE *file;
    p_join(path, dir, name);
    p_need(!unlink(path) || errno == ENOENT, path);
    file = fopen(path, "wb");
    p_need(file && fwrite(data, 1, n, file) == n && !fclose(file), path);
    at[0].tv_sec = at[1].tv_sec = when;
    at[0].tv_nsec = at[1].tv_nsec = 0;
    p_need(!chmod(path, mode) && !utimensat(AT_FDCWD, path, at, 0), path);
}

static size_t p_read(const char *path, char *data, size_t cap)
{
    FILE *file = fopen(path, "rb");
    size_t n;
    p_need(file != NULL, path);
    n = fread(data, 1, cap, file);
    p_need(!ferror(file) && n < cap && !fclose(file), path);
    data[n] = 0;
    return n;
}

static int p_drop(const char *path, const struct stat *st, int kind, struct FTW *where)
{
    (void)st;
    (void)kind;
    (void)where;
    return remove(path);
}

static void p_clear(const char *dir)
{
    p_need(!nftw(dir, p_drop, 16, FTW_DEPTH | FTW_PHYS) || errno == ENOENT, dir);
}

static int p_note(const char *path, const struct stat *st, int kind, struct FTW *where)
{
    const size_t n = strlen(path);
    (void)st;
    (void)where;
    if (kind == FTW_DNR || kind == FTW_NS || p_list->n == P_NAMES || n - p_skip >= P_NAME)
        return 1;
    memcpy(p_list->path[p_list->n++], path + p_skip, n - p_skip + 1);
    return 0;
}

static int p_compare(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

/* Each name starts with `/`. The tree itself is the empty name. */
static void p_walk(const char *dir, PNames *names)
{
    names->n = 0;
    p_list = names;
    p_skip = strlen(dir);
    p_need(!nftw(dir, p_note, 16, FTW_PHYS), "walk of a tree");
    qsort(names->path, names->n, P_NAME, p_compare);
}

static int p_bytes(const char *a, const char *b)
{
    FILE *one = fopen(a, "rb"), *two = fopen(b, "rb");
    int c = 0, d = 0;
    p_need(one && two, "open of a file in a tree");
    while (c == d && c != EOF) {
        c = fgetc(one);
        d = fgetc(two);
    }
    p_need(!ferror(one) && !ferror(two) && !fclose(one) && !fclose(two), "read in a tree");
    return c == d;
}

static const char *p_twin(const char *name)
{
    char path[2][P_PATH], link[2][P_PATH];
    struct stat st[2];
    ssize_t n[2];
    int i;
    for (i = 0; i < 2; ++i) {
        snprintf(path[i], P_PATH, "%s%s", p_side[i], name);
        p_need(!lstat(path[i], &st[i]), path[i]);
    }
    if ((st[0].st_mode & S_IFMT) != (st[1].st_mode & S_IFMT))
        return "kind";
    if (st[0].st_mode != st[1].st_mode)
        return "permission bits";
    if (S_ISLNK(st[0].st_mode)) {
        for (i = 0; i < 2; ++i)
            n[i] = readlink(path[i], link[i], P_PATH);
        return n[0] > 0 && n[0] == n[1] && !memcmp(link[0], link[1], (size_t)n[0]) ? NULL : "link";
    }
    if (!S_ISREG(st[0].st_mode))
        return NULL;
    if (st[0].st_size != st[1].st_size)
        return "size";
    return p_bytes(path[0], path[1]) ? NULL : "bytes";
}

static void p_trees(const char *name)
{
    char text[P_NAME + 64];
    size_t i = 0, j = 0;
    unsigned bad = 0;
    p_walk(p_side[0], &p_names[0]);
    p_walk(p_side[1], &p_names[1]);
    while (i < p_names[0].n || j < p_names[1].n) {
        const char *a = i < p_names[0].n ? p_names[0].path[i] : NULL;
        const char *b = j < p_names[1].n ? p_names[1].path[j] : NULL;
        const int way = !a ? 1 : !b ? -1 : strcmp(a, b);
        const char *fault = way < 0 ? "only in A" : way > 0 ? "only in B" : p_twin(a);
        if (fault) {
            ++bad;
            snprintf(text, sizeof(text), "%s: %s", way > 0 ? b : a, fault);
            printf("  tree: %s\n", text);
        }
        i += way <= 0;
        j += way >= 0;
    }
    p_check(!bad && p_names[0].n > 1, name, "the two trees are equal");
}

/* FNV-1a on names, modes and bytes, to see a change of one tree. */
static unsigned long long p_mix(unsigned long long hash, const void *data, size_t n)
{
    const unsigned char *p = data;
    size_t i;
    for (i = 0; i < n; ++i)
        hash = (hash ^ p[i]) * 1099511628211ULL;
    return hash;
}

static unsigned long long p_stamp(const char *dir)
{
    static PNames names;
    unsigned long long hash = 14695981039346656037ULL;
    char path[P_PATH], block[4096];
    struct stat st;
    size_t i, n;
    FILE *file;
    p_walk(dir, &names);
    for (i = 0; i < names.n; ++i) {
        snprintf(path, sizeof(path), "%s%s", dir, names.path[i]);
        p_need(!lstat(path, &st), path);
        hash = p_mix(hash, names.path[i], strlen(names.path[i]) + 1);
        hash = p_mix(hash, &st.st_mode, sizeof(st.st_mode));
        if (!S_ISREG(st.st_mode))
            continue;
        file = fopen(path, "rb");
        p_need(file != NULL, path);
        while ((n = fread(block, 1, sizeof(block), file)) > 0)
            hash = p_mix(hash, block, n);
        p_need(!ferror(file) && !fclose(file), path);
    }
    return hash;
}

/* The same edit in the two trees. */
static void p_edit(const char *name, const char *text, time_t when)
{
    int i;
    for (i = 0; i < 2; ++i)
        p_put(p_side[i], name, text, strlen(text), 0600, when);
}

static void p_remove(const char *name)
{
    char path[P_PATH];
    int i;
    for (i = 0; i < 2; ++i) {
        p_join(path, p_side[i], name);
        p_need(!unlink(path), path);
    }
}

/* text NULL: the file is in neither tree. */
static void p_has(const char *step, const char *name, const char *text)
{
    static char data[P_TEXT];
    char path[P_PATH], part[P_PATH + 32];
    struct stat st;
    int i, ok;
    for (i = 0; i < 2; ++i) {
        p_join(path, p_side[i], name);
        ok = lstat(path, &st) ? !text && errno == ENOENT
                              : text && p_read(path, data, sizeof(data)) == strlen(text) &&
                                    !strcmp(data, text);
        snprintf(part, sizeof(part), "%s in tree %c", name, "AB"[i]);
        p_check(ok, step, part);
    }
}

/* The four outputs of the diamond, for the bytes S and T of the sources. */
static void p_diamond(const char *step, const char *s, const char *t)
{
    char text[4][64];
    snprintf(text[0], sizeof(text[0]), "a(%s)", s);
    snprintf(text[1], sizeof(text[1]), "b(a(%s)%s)", s, t);
    snprintf(text[2], sizeof(text[2]), "c(a(%s))", s);
    snprintf(text[3], sizeof(text[3]), "d(b(a(%s)%s)c(a(%s)))", s, t, s);
    p_has(step, "output/obj/a.o", text[0]);
    p_has(step, "output/obj/b.o", text[1]);
    p_has(step, "output/obj/c.o", text[2]);
    p_has(step, "output/obj/app", text[3]);
}

static void p_fresh(void)
{
    static const char *const dirs[] = {
        "source", "source/src", "output", "output/obj", "bin", "bin/tools"
    };
    static char tool[4194304];
    const size_t n = p_read(p_self, tool, sizeof(tool));
    char path[P_PATH];
    size_t j;
    int i;
    for (i = 0; i < 2; ++i) {
        p_clear(p_side[i]);
        p_need(!mkdir(p_side[i], 0700), p_side[i]);
        for (j = 0; j < sizeof(dirs) / sizeof(*dirs); ++j) {
            p_join(path, p_side[i], dirs[j]);
            p_need(!mkdir(path, 0700), path);
        }
        p_put(p_side[i], "bin" P_TOOL, tool, n, 0700, 1000000000);
    }
    p_edit("source/src/seed.c", "S", 1000000000);
    p_edit("source/src/comment.c", "T", 1000000000);
}

/* Child processes. The replies go to files, so no pipe can block. */

static int p_reap(pid_t pid)
{
    struct timespec nap;
    int status = 0;
    unsigned i;
    pid_t got = 0;
    nap.tv_sec = 0;
    nap.tv_nsec = 5000000;
    for (i = 0; i < P_WAITS && !got; ++i) {
        got = waitpid(pid, &status, WNOHANG);
        if (!got)
            nanosleep(&nap, NULL);
    }
    if (got == pid)
        return WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status);
    kill(pid, SIGKILL);
    waitpid(pid, &status, 0);
    return P_LOST;
}

static void p_run(const char *const *words, PReply *r)
{
    char *argv[P_ARGS];
    int i, fd[3];
    pid_t pid;
    for (i = 0; words[i]; ++i)
        argv[i] = (char *)words[i];
    argv[i] = NULL;
    fflush(stdout);
    pid = fork();
    p_need(pid >= 0, "fork");
    if (!pid) {
        fd[0] = open("/dev/null", O_RDONLY);
        fd[1] = open(p_stream[0], O_WRONLY | O_CREAT | O_TRUNC, 0600);
        fd[2] = open(p_stream[1], O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (fd[0] < 0 || fd[1] < 0 || fd[2] < 0 || dup2(fd[0], 0) < 0 ||
            dup2(fd[1], 1) < 0 || dup2(fd[2], 2) < 0)
            _exit(126);
        for (i = 0; i < 3; ++i)
            close(fd[i]);
        execv(argv[0], argv);
        _exit(127);
    }
    r->status = p_reap(pid);
    for (i = 0; i < 2; ++i)
        r->n[i] = p_read(p_stream[i], r->data[i], P_TEXT);
}

static void p_start(const PStep *s, int native, PReply *r)
{
    const char *words[P_ARGS];
    int i, n = 0;
    words[n++] = native ? p_runner[s->plan] : p_langc;
    words[n++] = "--root";
    words[n++] = p_root;
    words[n++] = s->op;
    for (i = 0; s->opts[i]; ++i)
        words[n++] = s->opts[i];
    if (!native) {
        words[n++] = p_file;
        words[n++] = p_target[s->plan];
    }
    if (s->loc)
        words[n++] = s->loc;
    words[n] = NULL;
    ++p_starts[native];
    p_run(words, r);
}

static int p_is(const PReply *r, int which, const char *text)
{
    return r->n[which] == strlen(text) && !memcmp(r->data[which], text, r->n[which]);
}

static void p_replies(const PStep *s, const PReply *langc, const PReply *native)
{
    const unsigned failed = p_failed;
    int i;
    p_check(langc->status == native->status, s->name, "equal exit codes");
    p_check(native->status == s->code, s->name, "expected exit code");
    if (s->differ == P_SAME) {
        for (i = 0; i < 2; ++i)
            p_check(langc->n[i] == native->n[i] &&
                    !memcmp(langc->data[i], native->data[i], langc->n[i]),
                    s->name, i ? "equal stderr" : "equal stdout");
        p_check(strstr(native->data[0], s->out) != NULL, s->name, "expected part of stdout");
        p_check(!native->n[1], s->name, "empty stderr");
    }
    /* Contract, unit C 3d: "plan_command. On -1: stdout
       {"schema":"kiln-native-v1","error":"PLAN_LOC"}", with the stderr line
       of langc and exit 1. */
    if (s->differ == P_LOC) {
        p_check(p_is(langc, 0, s->out), s->name, "stdout of langc");
        p_check(p_is(native, 0, p_loc_out), s->name, "stdout of the runner");
        p_check(p_is(langc, 1, p_loc_err), s->name, "stderr of langc");
        p_check(p_is(native, 1, p_loc_err), s->name, "stderr of the runner");
    }
    /* Contract, unit C 3a: "argv[1] is not --root or the parser refuses:
       stderr usage: runner ... and exit 2". */
    if (s->differ == P_USAGE) {
        p_check(!langc->n[0] && !native->n[0], s->name, "empty stdout");
        p_check(p_is(langc, 1, p_langc_usage), s->name, "usage of langc");
        p_check(p_is(native, 1, p_runner_usage), s->name, "usage of the runner");
    }
    if (failed != p_failed)
        printf("  langc: exit %d\n  out: %s\n  err: %s\n  runner: exit %d\n  out: %s\n  err: %s\n",
               langc->status, langc->data[0], langc->data[1],
               native->status, native->data[0], native->data[1]);
}

#ifdef PAIR_TREE_FAULT
/* Change the last byte of the last store file of tree B. A second call
   puts the byte back. */
static void p_flip(void)
{
    char path[P_PATH];
    struct stat st;
    size_t i;
    int fd;
    char c;
    p_walk(p_side[1], &p_names[1]);
    for (i = p_names[1].n; i > 0; --i) {
        const char *name = p_names[1].path[i - 1];
        snprintf(path, sizeof(path), "%s%s", p_side[1], name);
        p_need(!lstat(path, &st), path);
        if (S_ISREG(st.st_mode) && st.st_size && !strncmp(name, "/output/.kiln/", 14))
            break;
    }
    p_need(i > 0, "a store file");
    p_need(!chmod(path, 0600) && (fd = open(path, O_RDWR)) >= 0, path);
    p_need(pread(fd, &c, 1, st.st_size - 1) == 1, path);
    c ^= 1;
    p_need(pwrite(fd, &c, 1, st.st_size - 1) == 1 && !close(fd), path);
    p_need(!chmod(path, st.st_mode & 07777), path);
}
#endif

static void p_step(const PStep *s)
{
    static PReply got[2];
    unsigned long long old[2];
    int i, native;
    ++p_steps;
    for (i = 0; i < 2; ++i)
        old[i] = p_stamp(p_side[i]);
    for (i = 0; i < 2; ++i) {
        native = p_crossed ? !i : i;
        p_need(!rename(p_side[i], p_root), "rename to the root");
        p_start(s, native, &got[native]);
        p_need(!rename(p_root, p_side[i]), "rename from the root");
    }
#ifdef PAIR_REPLY_FAULT
    if (!strcmp(s->name, P_COLD))
        got[1].data[0][got[1].n[0] / 2] ^= 1;
#endif
    p_replies(s, &got[0], &got[1]);
#ifdef PAIR_TREE_FAULT
    if (!strcmp(s->name, P_COLD))
        p_flip();
#endif
    p_trees(s->name);
#ifdef PAIR_TREE_FAULT
    if (!strcmp(s->name, P_COLD))
        p_flip();
#endif
    if (strcmp(s->op, "build"))
        for (i = 0; i < 2; ++i)
            p_check(old[i] == p_stamp(p_side[i]), s->name, "a query changes no file");
}

static void p_act(const char *name, int plan, const char *op, const char *const *opts,
                  const char *loc, int code, const char *out, int differ)
{
    PStep s;
    s.name = name;
    s.plan = plan;
    s.op = op;
    s.opts = opts;
    s.loc = loc;
    s.code = code;
    s.out = out;
    s.differ = differ;
    p_step(&s);
}

/* The runner in the tree of langc, and langc in the tree of the runner. */
static void p_cross(const char *name, int plan, const char *op, int code, const char *out)
{
    p_crossed = 1;
    p_act(name, plan, op, p_plain, NULL, code, out, P_SAME);
    p_crossed = 0;
}

static void p_compile(int plan, const char *file)
{
    static PReply r;
    const char *words[P_ARGS];
    char want[128];
    p_join(p_runner[plan], p_home, "run-");
    strcat(p_runner[plan], p_target[plan]);
    words[0] = p_langc;
    words[1] = "build";
    words[2] = file;
    words[3] = p_target[plan];
    words[4] = "-o";
    words[5] = p_runner[plan];
    words[6] = "--tcc";
    words[7] = p_tcc;
    words[8] = NULL;
    p_run(words, &r);
    ++p_compiles;
    snprintf(want, sizeof(want),
             "{\"schema\":\"kiln-native-v1\",\"target\":\"%s\",\"form\":\"runner\"}\n",
             p_target[plan]);
    if (!p_check(!r.status && p_is(&r, 0, want) && !r.n[1], p_target[plan], "make the runner")) {
        printf("  exit %d\n  out: %s\n  err: %s\n", r.status, r.data[0], r.data[1]);
        exit(2);
    }
}

static void p_write_plan(const char *path, const char *hex, const char *lang)
{
    FILE *file = fopen(path, "wb");
    p_need(file && fprintf(file, p_plan_text, hex, lang) > 0 && !fclose(file), path);
}

static void p_setup(const char *work)
{
    char other[P_PATH];
    Digest digest;
    int i, fd;
    p_join(p_home, work, "pair.XXXXXX");
    p_need(mkdtemp(p_home) != NULL, p_home);
    p_join(p_root, p_home, "root");
    p_join(p_side[0], p_home, "a");
    p_join(p_side[1], p_home, "b");
    p_join(p_absent, p_home, "absent");
    p_join(p_file, p_home, "plan.kiln");
    p_join(other, p_home, "other.kiln");
    p_join(p_stream[0], p_home, "stdout");
    p_join(p_stream[1], p_home, "stderr");
    p_fresh();
    fd = open(p_side[0], O_RDONLY | O_DIRECTORY);
    p_need(fd >= 0 && fs_digest(fd, "bin" P_TOOL, &digest) == FS_OK && !close(fd), "tool digest");
    p_write_plan(p_file, digest.hex, "C");
    p_write_plan(other, digest.hex, "D");
    for (i = 0; i < P_PLANS; ++i) {
#ifdef PAIR_PLAN_FAULT
        p_compile(i, other);
#else
        p_compile(i, p_file);
#endif
    }
}

#define P_HIT "\"status\":\"Ok\",\"starts\":0,\"executed\":[],\"hit\":[0,1,2,3],"
#define P_RUN(N) "\"status\":\"Ok\",\"starts\":" N ",\"executed\":[0,1,2,3],\"hit\":[],"
#define P_APP "output/obj/app"
#define P_COMMENT "source/src/comment.c"

static void p_serial(void)
{
    p_act("new tree", P_FULL, "dry-run", p_plain, NULL, 0,
          "\"hit\":[],\"will-run\":[0],\"may-run\":[1,2,3],\"blocked\":[],\"faults\":[]}\n", P_SAME);
    p_has("new tree", P_APP, NULL);
    p_act(P_COLD, P_FULL, "build", p_plain, NULL, 0, P_RUN("4"), P_SAME);
    p_diamond(P_COLD, "S", "T");
    p_act("build again", P_FULL, "build", p_plain, NULL, 0, P_HIT, P_SAME);
    p_cross("cross build", P_FULL, "build", 0, P_HIT);
    p_cross("cross dry-run", P_FULL, "dry-run", 0,
            "\"hit\":[0,1,2,3],\"will-run\":[],\"may-run\":[],\"blocked\":[],\"faults\":[]}\n");
    p_diamond("cross build", "S", "T");
    p_edit(P_COMMENT, "T", 1100000000);
    p_act("new time only", P_FULL, "build", p_plain, NULL, 0, P_HIT, P_SAME);

    p_edit(P_COMMENT, "U", 1100000000);
    p_act("changed source, dry-run", P_FULL, "dry-run", p_plain, NULL, 0,
          "\"hit\":[0,2],\"will-run\":[1],\"may-run\":[3],\"blocked\":[],\"faults\":[]}\n", P_SAME);
    /* docs/RUN.md: "Pending with the direct parent slots", so 2 is there too. */
    p_act("changed source, explain", P_FULL, "explain", p_plain, P_APP, 0,
          "\"location\":\"" P_APP "\",\"tree\":{\"slot\":3,\"rule\":\"d\","
          "\"decision\":{\"Pending\":[1,2]},\"parents\":[{\"slot\":1,\"rule\":\"b\","
          "\"decision\":{\"Miss\":{\"reason\":\"SourceChanged\",\"name\":\"" P_COMMENT "\",", P_SAME);
    p_act("changed source, impact", P_FULL, "impact", p_plain, P_COMMENT, 0,
          "\"reachable\":[1,3]}\n", P_SAME);
    p_diamond("changed source, queries", "S", "T");
    p_act("changed source, build", P_FULL, "build", p_plain, NULL, 0,
          "\"status\":\"Ok\",\"starts\":2,\"executed\":[1,3],\"hit\":[0,2],", P_SAME);
    p_diamond("changed source, build", "S", "U");
    p_edit(P_COMMENT, "T", 1100000000);
    p_act("old source again", P_FULL, "build", p_plain, NULL, 0, P_HIT, P_SAME);
    p_diamond("old source again", "S", "T");

    p_remove("output/obj/c.o");
    p_remove(P_APP);
    p_has("removed outputs", P_APP, NULL);
    p_act("removed outputs", P_FULL, "build", p_plain, NULL, 0, P_HIT, P_SAME);
    p_diamond("removed outputs", "S", "T");
    p_edit("output/obj/b.o", "junk", 1100000000);
    p_act("damaged output", P_FULL, "build", p_plain, NULL, 0, P_HIT, P_SAME);
    p_diamond("damaged output", "S", "T");

    p_act("forced dry-run", P_FULL, "dry-run", p_force, NULL, 0, "\"hit\":[],\"will-run\":[0", P_SAME);
    p_act("forced build", P_FULL, "build", p_force, NULL, 0, P_RUN("4"), P_SAME);
    p_act("two runs of each", P_FULL, "build", p_twice, NULL, 0, P_RUN("8"), P_SAME);
    p_edit("source/src/seed.c", "R", 1100000000);
    p_act("events", P_FULL, "build", p_events, NULL, 0, P_RUN("4"), P_SAME);
    p_diamond("events", "R", "T");
}

static void p_refusals(void)
{
    char keep[P_PATH];
    /* The plan has 28 declarations: 13 of def and tool, 8 rules, 7 targets. */
    static const char unknown[] =
        "{\"schema\":\"kiln-check-v1\",\"ok\":false,\"counts\":{\"parsed\":28,\"typed\":28,"
        "\"laws_discharged\":0,\"tests_passed\":0,\"circuit_rows\":0},\"diagnostics\":["
        "{\"code\":\"PLAN_LOC\",\"def\":\"\",\"line\":0,\"col\":0,\"message\":\"unknown location\","
        "\"hint\":\"give a location of the selected graph\"}]}\n";
    p_act("explain, unknown LOC", P_FULL, "explain", p_plain, "output/obj/zzz", 1, unknown, P_LOC);
    p_act("impact, unknown LOC", P_FULL, "impact", p_plain, "source/src/zzz.c", 1, unknown, P_LOC);
    p_act("explain, LOC --x", P_FULL, "explain", p_plain, "--x", 1, unknown, P_LOC);
    p_act("explain without LOC", P_FULL, "explain", p_plain, NULL, 2, "", P_USAGE);
    p_act("unknown option", P_FULL, "build", p_fast, NULL, 2, "", P_USAGE);
    p_act("option order", P_FULL, "build", p_order, NULL, 2, "", P_USAGE);
    p_act("unknown OP", P_FULL, "bake", p_plain, NULL, 2, "", P_USAGE);
    strcpy(keep, p_root);
    /* p_step moves the trees to p_root, so a root that is not there has its
       own runs here. */
    {
        static PReply got[2];
        PStep s;
        int i;
        s.name = "no root folder";
        s.plan = P_FULL;
        s.op = "build";
        s.opts = p_plain;
        s.loc = NULL;
        s.code = 1;
        /* docs/RUN.md: NotFound is "No such path". */
        s.out = "{\"schema\":\"kiln-host-v1\",\"error\":\"NotFound\"}\n";
        s.differ = P_SAME;
        strcpy(p_root, p_absent);
        for (i = 0; i < 2; ++i) {
            p_start(&s, i, &got[i]);
            p_check(access(p_absent, F_OK) && errno == ENOENT, s.name, "no new folder");
        }
        strcpy(p_root, keep);
        p_replies(&s, &got[0], &got[1]);
        p_trees(s.name);
    }
    p_edit("bin" P_TOOL, "x", 1100000000);
    p_act("changed tool, dry-run", P_FULL, "dry-run", p_plain, NULL, 0, "\"Tool\"", P_SAME);
    p_act("changed tool, build", P_FULL, "build", p_plain, NULL, 1, "\"Tool\"", P_SAME);
}

static void p_others(void)
{
    p_fresh();
    p_act("two workers", P_WIDE, "build", p_plain, NULL, 0, P_RUN("4"), P_SAME);
    p_diamond("two workers", "S", "T");
    p_cross("two workers, cross", P_WIDE, "build", 0, P_HIT);

    p_fresh();
    /* In this target slot 1 is c and slot 2 is b, so c starts before b. */
    p_act("other order, explain", P_BACK, "explain", p_plain, "output/obj/c.o", 0,
          "\"location\":\"output/obj/c.o\",\"tree\":{\"slot\":1,\"rule\":\"c\",", P_SAME);
    p_act("other order", P_BACK, "build", p_events, NULL, 0,
          "\"visits\":\"+0-0+1-1+2-2+3-3\"", P_SAME);
    p_diamond("other order", "S", "T");
    p_cross("other order, cross", P_BACK, "build", 0, P_HIT);

    p_fresh();
    p_act("failed command", P_FORK, "build", p_plain, NULL, 1, "{\"Exit\":[3,\"\",\"", P_SAME);
    p_has("failed command", "output/obj/bad.o", NULL);
    p_has("failed command", "output/obj/a.o", NULL);
    p_act("failed command, keep going", P_FORK, "build", p_keep, NULL, 1,
          "{\"Exit\":[3,\"\",\"", P_SAME);
    p_has("failed command, keep going", "output/obj/bad.o", NULL);
    p_has("failed command, keep going", "output/obj/a.o", "a(S)");
    p_act("failed command, dry-run", P_FORK, "dry-run", p_plain, NULL, 0,
          "\"hit\":[1],\"will-run\":[0],", P_SAME);

    p_fresh();
    p_act("no source, dry-run", P_GONE, "dry-run", p_plain, NULL, 0, "\"blocked\":[0]", P_SAME);
    p_act("no source, build", P_GONE, "build", p_plain, NULL, 1, "\"File\"", P_SAME);
    p_has("no source, build", "output/obj/bad.o", NULL);
    p_edit("source/src/gone.c", "G", 1000000000);
    p_act("source is back", P_GONE, "build", p_plain, NULL, 0,
          "\"status\":\"Ok\",\"starts\":1,\"executed\":[0],\"hit\":[],", P_SAME);
    p_has("source is back", "output/obj/bad.o", "g(G)");

    p_fresh();
    p_act("output not made", P_NONE, "build", p_plain, NULL, 1, "\"MISSING_OUTPUT\"", P_SAME);
    p_has("output not made", "output/obj/bad.o", NULL);
    p_act("one file too many", P_MORE, "build", p_plain, NULL, 1, "\"WRITE_UNDECLARED\"", P_SAME);
    p_has("one file too many", "output/obj/bad.o", NULL);
    p_has("one file too many", "output/obj/bad.o.more", NULL);
}

int main(int argc, char **argv)
{
    if (argc > 0 && !strcmp(argv[0], P_TOOL))
        return p_tool(argc, argv);
    if (argc != 4) {
        fputs("usage: pair-test LANGC TCC WORK\n", stderr);
        return 2;
    }
    p_self = argv[0];
    p_langc = argv[1];
    p_tcc = argv[2];
    umask(077);
    p_setup(argv[3]);
    p_serial();
    p_refusals();
    p_others();
    p_check(p_starts[0] == p_steps + 1 && p_starts[1] == p_starts[0] && p_compiles == P_PLANS,
            "counts", "one start of each program in each step");
    printf("s10 pair: %s (%u checks, %u failed, %u steps, %u langc starts, %u runner starts, "
           "%u runners made)\n", p_failed ? "FAILED" : "ok", p_checks, p_failed, p_steps,
           p_starts[0], p_starts[1], p_compiles);
    if (!p_failed)
        p_clear(p_home);
    return p_failed != 0;
}
