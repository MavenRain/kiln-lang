/* The command `langc build FILE TARGET -o OUT FORM`, where FORM is `--graph`,
   `--compdb`, `--ninja`, `--make` or `--nix`.
   Usage: export-test LANGC FIXTURES WORK. FIXTURES is this folder. WORK is an
   empty folder, and the test leaves its files there.
   Each expected value comes from docs/EXPORT.md, from the text of a plan or
   from a hand-written file in FIXTURES. Only two replies come from the program
   under test: the reply to an unknown target and the reply to a FILE that does
   not check. They must be those of `--c99`. */
#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "strict.h"

#define X_OLD "old\n"
#define X_DIGEST "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
#define X_COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* A blob has space for one byte more than s_read accepts, and a zero. */
enum { X_FILE = S_BYTES + 2, X_WORDS = 10, X_SECONDS = 60, X_LOST = -1 };
enum { X_NAMES = 9, X_PAIRS = 5, X_ARGS = 17 };
enum { X_FORMATS = 5, X_PLANS = 12 };

typedef struct { int ok; size_t n; char data[X_FILE]; } XBlob;
typedef struct { int status; XBlob out, err; } XReply;
typedef struct { const char *name; int compdb, optional; } XPlan;

/* The values that a part of a document must have. An array of names ends with
   NULL. An array of XRef ends with an entry that has no text. */
typedef struct { const char *kind, *role, *text; } XRef;
typedef struct {
    const char *name;
    unsigned rank;
    const char *needs[X_NAMES];
    const char *tool, *digest;
    int deterministic;
    XRef cwd;
    unsigned seconds, out_cap, err_cap;
    const char *env[X_PAIRS][2];
    XRef args[X_ARGS], outputs[X_NAMES];
} XAction;
typedef struct {
    unsigned rules, most_workers, workers;
    const char *slots[X_NAMES], *unlisted[X_NAMES];
    size_t count;
    const XAction *actions;
} XGraph;
/* output NULL: the entry has no output field. */
typedef struct { const char *file, *args[X_ARGS], *output; } XEntry;

/* The next value of an array or object. */
typedef struct { const SNode *at; const char *name; } XWalk;

static unsigned x_checks, x_failed;
static const char *x_langc, *x_fixtures, *x_work, *x_out, *x_err;
static XReply x_reply, x_first;
static XBlob x_got, x_want;
static SDoc x_doc;

static const XPlan x_plans[] = {
    { "two", 1, 0 },
    { "shared", 1, 0 },
    { "quote", 1, 0 },
    { "discover", 1, 0 },
    { "random", 1, 0 },
    { "many", 1, 0 },
    { "pack", 0, 0 },
    { "empty", 1, 1 },
    { "reserved", 0, 1 },
};

/* The table of guarantees. The columns are x_formats: K kept, L lost,
   R refused, T tool option, D data. */
static const char *const x_formats[X_FORMATS] = { "ninja", "make", "nix", "graph", "compdb" };
static const struct { const char *text, *marks; } x_rows[] = {
    { "declared inputs", "KKKDL" },
    { "declared outputs", "KKKDL" },
    { "refusal of undeclared writes", "LLLLL" },
    { "content keys", "LLKLL" },
    { "new run after a changed command", "KLKDL" },
    { "early cutoff by content", "KLLLL" },
    { "equal actions run one time", "KKKDL" },
    { "at most k actions", "KLLDL" },
    { "stop and keep-going", "TTTLL" },
    { "discovered inputs", "RRRDL" },
    { "packages", "RRRDR" },
    { "clean environment", "KKKDL" },
    { "program name in argv[0]", "LLLDL" },
    { "digest check of the tool", "LLLDL" },
    { "time limit", "LLLDL" },
    { "limits of the two streams", "LLLDL" },
    { "a failed action publishes nothing", "LKKLL" },
    { "atomic set of outputs", "LKKLL" },
    { "recovery from the journal", "LLLLL" },
};

/* These tables come by hand from the text of two.kiln and many.kiln and from
   docs/EXPORT.md. They do not come from the JSON files in FIXTURES. */
static const XAction x_two_actions[] = {
    {
        .name = "a0", .rank = 0, .needs = { NULL },
        .tool = "/usr/bin/cc", .digest = X_DIGEST, .deterministic = 1,
        .cwd = { NULL, "output", "obj/work" },
        .seconds = 10, .out_cap = 4096, .err_cap = 2048,
        .env = { { NULL, NULL } },
        .args = { { "literal", NULL, "-c" }, { "read", "source", "src/a.c" },
                  { "literal", NULL, "-o" }, { "write", "output", "obj/a.o" } },
        .outputs = { { NULL, "output", "obj/a.o" } },
    },
    {
        .name = "a1", .rank = 1, .needs = { "a0", NULL },
        .tool = "/usr/bin/cc", .digest = X_DIGEST, .deterministic = 1,
        .cwd = { NULL, "output", "out/link" },
        .seconds = 30, .out_cap = 1024, .err_cap = 512,
        .env = { { "LC_ALL", "C" }, { NULL, NULL } },
        .args = { { "read", "output", "obj/a.o" }, { "literal", NULL, "-o" },
                  { "write", "output", "out/app" } },
        .outputs = { { NULL, "output", "out/app" } },
    },
};
static const XGraph x_two = {
    .rules = 3, .most_workers = 2, .workers = 1,
    .slots = { "a1", "a0", NULL }, .unlisted = { "a1", NULL },
    .count = X_COUNT(x_two_actions), .actions = x_two_actions,
};
static const XEntry x_two_entry = {
    .file = "source/src/a.c",
    .args = { "bin/usr/bin/cc", "-c", "source/src/a.c", "-o", "output/obj/a.o", NULL },
    .output = "output/obj/a.o",
};

static const XAction x_many_actions[] = {
    {
        .name = "a0", .rank = 0, .needs = { NULL },
        .tool = "/usr/bin/cc", .digest = X_DIGEST, .deterministic = 1,
        .cwd = { NULL, "output", "obj/work" },
        .seconds = 10, .out_cap = 4096, .err_cap = 4096,
        .env = { { NULL, NULL } },
        .args = { { "literal", NULL, "-c" }, { "read", "source", "src/a.c" },
                  { "literal", NULL, "-MMD" }, { "literal", NULL, "-MF" },
                  { "write", "output", "obj/a.d" }, { "literal", NULL, "-o" },
                  { "write", "output", "obj/a.o" } },
        .outputs = { { NULL, "output", "obj/a.o" }, { NULL, "output", "obj/a.d" } },
    },
};
static const XGraph x_many = {
    .rules = 1, .most_workers = 1, .workers = 1,
    .slots = { "a0", NULL }, .unlisted = { NULL },
    .count = X_COUNT(x_many_actions), .actions = x_many_actions,
};
/* Two outputs, thus no output field. */
static const XEntry x_many_entry = {
    .file = "source/src/a.c",
    .args = { "bin/usr/bin/cc", "-c", "source/src/a.c", "-MMD", "-MF", "output/obj/a.d",
              "-o", "output/obj/a.o", NULL },
    .output = NULL,
};

static void x_check(int ok, const char *name, const char *part)
{
    ++x_checks;
    if (!ok) {
        ++x_failed;
        printf("FAIL %s: %s\n", name, part);
    }
}

/* A fault of the test itself, not a check. */
static void x_need(int ok, const char *what)
{
    if (!ok) {
        fprintf(stderr, "export-test: cannot continue: %s\n", what);
        exit(2);
    }
}

/* Texts stay until the end of the program. */
static const char *x_glue(const char *a, const char *b, const char *c, const char *d)
{
    static char text[1 << 19];
    static size_t used;
    size_t n = strlen(a) + strlen(b) + strlen(c) + strlen(d) + 1;
    char *s = text + used;
    x_need(n <= sizeof(text) - used, "space for texts");
    snprintf(s, n, "%s%s%s%s", a, b, c, d);
    used += n;
    return s;
}

/* Files and folders. */

static const char *x_plan(const char *name)
{
    return x_glue(x_fixtures, "/", name, ".kiln");
}

static int x_exists(const char *path)
{
    struct stat st;
    return !lstat(path, &st);
}

/* ok is 0 if the file is absent or too large. */
static void x_load(const char *path, XBlob *b)
{
    FILE *f = fopen(path, "rb");
    b->ok = 0;
    b->n = 0;
    if (f) {
        b->n = fread(b->data, 1, X_FILE - 1, f);
        b->ok = !ferror(f) && fgetc(f) == EOF;
        fclose(f);
    }
    b->data[b->n] = 0;
}

static void x_put(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    x_need(f != NULL, "write a file in WORK");
    x_need(fputs(text, f) >= 0, "write a file in WORK");
    x_need(!fclose(f), "write a file in WORK");
}

static int x_is(const XBlob *b, const char *text)
{
    return b->ok && b->n == strlen(text) && !memcmp(b->data, text, b->n);
}

/* The count of the names in a folder that start with prefix, or -1. */
static int x_names(const char *folder, const char *prefix)
{
    DIR *d = opendir(folder);
    struct dirent *e;
    int n = 0;
    if (!d)
        return -1;
    while ((e = readdir(d)) != NULL)
        n += strcmp(e->d_name, ".") && strcmp(e->d_name, "..") &&
             !strncmp(e->d_name, prefix, strlen(prefix));
    closedir(d);
    return n;
}

static const char *x_folder(const char *name)
{
    const char *path = x_glue(x_work, "/", name, "");
    x_need(!mkdir(path, 0700), "WORK is not an empty folder");
    return path;
}

/* Processes. */

static void x_child(char **argv)
{
    int in = open("/dev/null", O_RDONLY | O_CLOEXEC);
    int out = open(x_out, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    int err = open(x_err, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (in >= 0 && out >= 0 && err >= 0 && dup2(in, 0) == 0 && dup2(out, 1) == 1 &&
        dup2(err, 2) == 2) {
        signal(SIGALRM, SIG_DFL);
        alarm(X_SECONDS);
        execv(argv[0], argv);
    }
    _exit(127);
}

/* Start langc with these words and wait. The result is in x_reply. status is
   X_LOST after a signal, thus also after X_SECONDS. */
static void x_run(const char *const *words)
{
    char *argv[X_WORDS] = { (char *)x_langc };
    size_t i;
    int status = 0;
    pid_t pid, got;
    for (i = 0; words[i]; ++i) {
        x_need(i + 2 < X_WORDS, "space for words");
        argv[i + 1] = (char *)words[i];
    }
    fflush(stdout);
    pid = fork();
    x_need(pid >= 0, "fork");
    if (!pid)
        x_child(argv);
    do
        got = waitpid(pid, &status, 0);
    while (got < 0 && errno == EINTR);
    x_need(got == pid, "waitpid");
    x_reply.status = WIFEXITED(status) ? WEXITSTATUS(status) : X_LOST;
    x_load(x_out, &x_reply.out);
    x_load(x_err, &x_reply.err);
}

/* out NULL: the words have no `-o OUT`. more NULL: no word after form. */
static void x_build(const char *plan, const char *target, const char *out, const char *form,
                    const char *more)
{
    const char *full[] = { "build", x_plan(plan), target, "-o", out, form, more, NULL };
    const char *bare[] = { "build", x_plan(plan), target, form, more, NULL };
    if (out)
        x_run(full);
    else
        x_run(bare);
}

static void x_exit(const char *name, int want)
{
    char part[64];
    snprintf(part, sizeof(part), "exit %d, not %d", x_reply.status, want);
    x_check(x_reply.status == want, name, part);
}

/* Good exports. form is the option, thus form + 2 is the name of the format. */

static void x_same(const char *name, const char *path, const char *fixture)
{
    x_load(path, &x_got);
    x_load(fixture, &x_want);
    x_check(x_want.ok && x_want.n && x_got.ok && x_got.n == x_want.n &&
                !memcmp(x_got.data, x_want.data, x_got.n),
            name, x_glue(path, " is not equal to ", fixture, ""));
}

static const char *x_run_name(const char *folder, const char *plan, const char *form)
{
    return x_glue(folder + strlen(x_work) + 1, "/", plan, x_glue(" ", form, "", ""));
}

static void x_accepted(const char *name, const char *form)
{
    x_exit(name, 0);
    x_check(x_is(&x_reply.out, x_glue("{\"schema\":\"kiln-export-v1\",\"format\":\"", form + 2,
                                      "\"}\n", "")),
            name, "reply");
    x_check(x_is(&x_reply.err, ""), name, "empty stderr");
}

static void x_good(const char *plan, const char *want, const char *folder, const char *form)
{
    const char *name = x_run_name(folder, plan, form);
    const char *out = x_glue(folder, "/", plan, ".json");
    const char *side = x_glue(out, ".graph.json", "", "");
    const char *graph = x_glue(x_fixtures, "/", want, ".graph.json");
    x_build(plan, "all", out, form, NULL);
    x_accepted(name, form);
    if (strcmp(form, "--graph")) {
        x_same(name, out, x_glue(x_fixtures, "/", want, ".compdb.json"));
        x_same(name, side, graph);
    } else {
        x_same(name, out, graph);
        x_check(!x_exists(side), name, "--graph writes no OUT.graph.json");
    }
    x_check(!x_names(folder, ".kiln-"), name, "no temporary name stays");
}

static void x_both(const XPlan *p, const char *one, const char *two)
{
    const char *a = x_glue(one, "/", p->name, ".json"), *b = x_glue(two, "/", p->name, ".json");
    const char *name = x_glue(p->name, " in two folders", "", "");
    x_good(p->name, p->name, one, "--graph");
    x_good(p->name, p->name, two, "--graph");
    x_same(name, a, b);
    if (p->compdb) {
        x_good(p->name, p->name, one, "--compdb");
        x_good(p->name, p->name, two, "--compdb");
        x_same(name, a, b);
        x_same(name, x_glue(a, ".graph.json", "", ""), x_glue(b, ".graph.json", "", ""));
    }
}

static void x_exports(const char *one, const char *two)
{
    size_t i;
    for (i = 0; i < X_COUNT(x_plans); ++i)
        if (x_plans[i].optional && !x_exists(x_plan(x_plans[i].name)))
            printf("skip %s\n", x_plans[i].name);
        else
            x_both(&x_plans[i], one, two);
}

/* A stored import denotes the same plan as split.kiln. Each successful export
   replaces an old OUT. Only --compdb replaces the old graph beside it. */
static void x_stored(void)
{
    static const char *const ends[X_FORMATS] = {
        ".ninja", ".mk", ".nix", ".graph.json", ".compdb.json"
    };
    const char *folder = x_folder("stored");
    const char *db = x_glue(folder, "/store.db", "", "");
    const char *file = x_glue(folder, "/Use.kiln", "", "");
    const char *out = x_glue(folder, "/out", "", "");
    const char *side = x_glue(out, ".graph.json", "", "");
    const char *add[] = { "--db", db, "add", x_plan("SplitModel"), NULL };
    size_t i;
    x_put(file, "import SplitModel\n"
                "target all : Graph 3 2 := graph 1 (cons second (cons first nil))\n");
    x_run(add);
    x_exit("add SplitModel", 0);
    for (i = 0; i < X_FORMATS; ++i) {
        const char *form = x_glue("--", x_formats[i], "", "");
        const char *name = x_run_name(folder, "Use", form);
        const char *words[] = { "--db", db, "build", file, "all", "-o", out, form, NULL };
        x_put(out, X_OLD);
        x_put(side, X_OLD);
        x_run(words);
        x_accepted(name, form);
        x_same(name, out, x_glue(x_fixtures, "/two", ends[i], ""));
        if (!strcmp(form, "--compdb"))
            x_same(name, side, x_glue(x_fixtures, "/two.graph.json", "", ""));
        else {
            x_load(side, &x_got);
            x_check(x_is(&x_got, X_OLD), name, "old graph stays");
        }
        x_check(!x_names(folder, ".kiln-"), name, "no temporary name stays");
    }
}

/* Refusals. */

static void x_unsupported(const char *name, const char *form, const char *reason,
                          const char *action)
{
    x_exit(name, 1);
    x_check(x_is(&x_reply.out,
                 x_glue("{\"schema\":\"kiln-export-v1\",\"error\":\"EXPORT_UNSUPPORTED\","
                        "\"format\":\"",
                        form + 2, "\",\"reason\":\"",
                        x_glue(reason, "\",\"action\":", action, "}\n"))),
            name, "reply");
    x_check(x_is(&x_reply.err, ""), name, "empty stderr");
}

static void x_refused(const char *plan, const char *reason, const char *action,
                      const char *folder)
{
    const char *name = x_glue(plan, " --compdb refusal", "", "");
    const char *out = x_glue(folder, "/", plan, ".json");
    x_put(out, X_OLD);
    x_build(plan, "all", out, "--compdb", NULL);
    x_unsupported(name, "--compdb", reason, action);
    x_load(out, &x_got);
    x_check(x_is(&x_got, X_OLD), name, "OUT keeps its content");
    x_check(!x_exists(x_glue(out, ".graph.json", "", "")), name, "no OUT.graph.json");
    x_check(!x_names(folder, ".kiln-"), name, "no temporary name stays");
}

static void x_wrong(const char *name, const char *folder, const char *out, const char *form,
                    const char *more)
{
    x_build("two", "all", out, form, more);
    x_exit(name, 2);
    x_check(x_is(&x_reply.out, ""), name, "empty stdout");
    x_check(!strncmp(x_reply.err.data, "usage: ", 7), name, "usage on stderr");
    x_check(!x_names(folder, ""), name, "no OUT");
}

static void x_words(const char *folder)
{
    const char *out = x_glue(folder, "/out.json", "", "");
    x_wrong("--graph two times", folder, out, "--graph", "--graph");
    x_wrong("--graph --c99", folder, out, "--graph", "--c99");
    x_wrong("a word after --graph", folder, out, "--graph", "more");
    x_wrong("no OUT", folder, NULL, "--graph", NULL);
    x_wrong("--Graph", folder, out, "--Graph", NULL);
}

static void x_write_error(const char *name, const char *form)
{
    x_exit(name, 1);
    x_check(x_is(&x_reply.err, ""), name, "empty stderr");
    x_check(x_is(&x_reply.out,
                 x_glue("{\"schema\":\"kiln-export-v1\",\"error\":\"OUT_WRITE\",\"format\":\"",
                        form + 2, "\"}\n", "")),
            name, "reply");
}

static void x_absent(const char *form)
{
    const char *name = x_glue("no folder for OUT, ", form, "", "");
    x_build("two", "all", x_glue(x_work, "/absent/two.json", "", ""), form, NULL);
    x_write_error(name, form);
}

static int x_equal(const XBlob *a, const XBlob *b)
{
    return a->ok && b->ok && a->n == b->n && !memcmp(a->data, b->data, a->n);
}

/* The runs of x_unknown and x_unknown_as have the same OUT, thus a reply can
   have its name. x_unknown is first: it puts the reply to --c99 in x_first. */
static void x_unknown_as(const char *folder, const char *form)
{
    const char *name = x_glue("unknown target ", form, "", "");
    x_build("two", "nosuch", x_glue(folder, "/out", "", ""), form, NULL);
    x_exit(name, x_first.status);
    x_check(x_equal(&x_reply.out, &x_first.out), name, "stdout of --c99");
    x_check(x_equal(&x_reply.err, &x_first.err), name, "stderr of --c99");
    x_check(!x_names(folder, ""), name, "no file");
}

static void x_unknown(const char *folder)
{
    x_build("two", "nosuch", x_glue(folder, "/out", "", ""), "--c99", NULL);
    x_first = x_reply;
    x_check(x_first.status == 1, "unknown target --c99", "exit 1");
    x_check(strstr(x_first.out.data, "PLAN_TARGET") || strstr(x_first.err.data, "PLAN_TARGET"),
            "unknown target --c99", "PLAN_TARGET");
    x_unknown_as(folder, "--graph");
    x_unknown_as(folder, "--compdb");
}

/* --ninja, --make and --nix. Each writes OUT and no second file. The count of all
   names in the folder shows this, also for a temporary name that the test does
   not know. end is the end of the names of OUT and of the fixture. plans and
   refusals end with NULL. */

typedef struct { const char *plan, *reason; } XRefusal;
typedef struct {
    const char *form, *end, *plans[X_PLANS];
    XRefusal refusals[X_NAMES];
} XTool;

/* words has a working folder with five components, an empty literal, an empty
   value and characters that the shell or a format can read as its own. folders
   has two outputs in two folders, and their order is not that of the arguments. */

static const XTool x_ninja = {
    .form = "--ninja", .end = ".ninja",
    .plans = { "two", "shared", "quote", "many", "empty", "words", "folders", NULL },
    .refusals = { { "reserved", "reserved-root" }, { "random", "nondeterministic" },
                  { "pack", "pack" }, { "discover", "discovery" }, { NULL, NULL } },
};
static const XTool x_make = {
    .form = "--make", .end = ".mk",
    .plans = { "two", "shared", "quote", "empty", "words", NULL },
    .refusals = { { "reserved", "reserved-root" }, { "random", "nondeterministic" },
                  { "pack", "pack" }, { "discover", "discovery" },
                  { "many", "many-outputs" }, { "folders", "many-outputs" }, { NULL, NULL } },
};
/* Nix does not refuse two outputs, thus many is a good export here. In second,
   an action reads the second output of a different action. In equal, two equal
   actions come before the action that makes an input. Only one of them has a
   number. */
static const XTool x_nix = {
    .form = "--nix", .end = ".nix",
    .plans = { "two", "shared", "quote", "many", "second", "equal", "empty", "words", "folders",
               NULL },
    .refusals = { { "reserved", "reserved-root" }, { "random", "nondeterministic" },
                  { "pack", "pack" }, { "discover", "discovery" }, { NULL, NULL } },
};

static void x_tool_good(const XTool *t, const char *plan, const char *want, const char *folder)
{
    const char *name = x_run_name(folder, plan, t->form);
    const char *out = x_glue(folder, "/", plan, t->end);
    int before = x_names(folder, "");
    x_build(plan, "all", out, t->form, NULL);
    x_accepted(name, t->form);
    x_same(name, out, x_glue(x_fixtures, "/", want, t->end));
    x_check(x_names(folder, "") == before + 1, name,
            "OUT is the one new file, with no OUT.graph.json");
}

static void x_tool_both(const XTool *t, const char *plan, const char *want, const char *one,
                        const char *two)
{
    x_tool_good(t, plan, want, one);
    x_tool_good(t, plan, want, two);
    x_same(x_glue(plan, " ", t->form, " in two folders"), x_glue(one, "/", plan, t->end),
           x_glue(two, "/", plan, t->end));
}

/* One run with no old OUT, then one run with an old OUT. */
static void x_tool_refused_at(const XTool *t, const XRefusal *r, const char *action,
                              const char *folder)
{
    const char *fresh = x_glue(r->plan, " ", t->form, " refusal, no old OUT");
    const char *kept = x_glue(r->plan, " ", t->form, " refusal, old OUT");
    const char *out = x_glue(folder, "/", r->plan, t->end);
    int before = x_names(folder, "");
    x_build(r->plan, "all", out, t->form, NULL);
    x_unsupported(fresh, t->form, r->reason, action);
    x_check(x_names(folder, "") == before, fresh, "no new file");
    x_put(out, X_OLD);
    x_build(r->plan, "all", out, t->form, NULL);
    x_unsupported(kept, t->form, r->reason, action);
    x_load(out, &x_got);
    x_check(x_is(&x_got, X_OLD), kept, "OUT keeps its content");
    x_check(x_names(folder, "") == before + 1, kept, "no new file");
}

/* Each of these plans has one action, thus its number is 0. */
static void x_tool_refused(const XTool *t, const XRefusal *r, const char *folder)
{
    x_tool_refused_at(t, r, "0", folder);
}

/* A program that does not know the form passes these checks too. x_tool_good
   shows that it knows the form. */
static void x_tool_words(const XTool *t, const char *folder)
{
    const char *out = x_glue(folder, "/out", t->end, "");
    x_wrong(x_glue(t->form, " two times", "", ""), folder, out, t->form, t->form);
    x_wrong(x_glue(t->form, " --c99", "", ""), folder, out, t->form, "--c99");
    x_wrong(x_glue("a word after ", t->form, "", ""), folder, out, t->form, "more");
    x_wrong(x_glue("no OUT, ", t->form, "", ""), folder, NULL, t->form, NULL);
}

/* target is the folder of x_unknown. */
static void x_tool(const XTool *t, const char *target)
{
    const char *format = t->form + 2;
    const char *one = x_folder(x_glue(format, "-one", "", ""));
    const char *two = x_folder(x_glue(format, "-two", "", ""));
    const char *refused = x_folder(x_glue(format, "-refused", "", ""));
    unsigned checks = x_checks, failed = x_failed;
    size_t i;
    for (i = 0; t->plans[i]; ++i)
        x_tool_both(t, t->plans[i], t->plans[i], one, two);
    x_tool_both(t, "split", "two", one, two);
    for (i = 0; t->refusals[i].plan; ++i)
        x_tool_refused(t, &t->refusals[i], refused);
    x_absent(t->form);
    x_unknown_as(target, t->form);
    x_tool_words(t, x_folder(x_glue(format, "-words", "", "")));
    printf("%s: %u checks, %u failed\n", format, x_checks - checks, x_failed - failed);
}

/* The reader itself. */

static int x_reads(const char *text)
{
    return s_read(&x_doc, text, strlen(text)) != NULL;
}

/* n arrays, one in the other. */
static int x_nested(size_t n)
{
    memset(x_got.data, '[', n);
    memset(x_got.data + n, ']', n);
    return s_read(&x_doc, x_got.data, 2 * n) != NULL;
}

static void x_reader(void)
{
    static const char *const good[] = {
        "[]", "[\n[]\n,\n{}\n]\n", "{\"a\":{\"a\":0},\"b\":10}\n", "[true,false,null]",
        "\" !~\"",
    };
    static const char *const bad[] = {
        "", "\n", "\n[]", "[1, 2]", "[1,\t2]", "[1,\r\n2]", "[] ", "\"\t\"", "\"\n\"", "\"\x7f\"",
        "\"\xc3\xa9\"", "\"\\n\"", "\"\\/\"", "\"\\u0041\"", "\"a", "\"a\\\"", "{\"a\":1,\"a\":2}",
        "[01]", "[00]", "[-1]", "[1.5]", "[1e2]", "[1234567890123456789]", "[][]", "[]x", "[1,]",
        "[,1]", "[1 2]", "[1", "[1}", "{\"a\"}", "{\"a\",1}", "{1:1}", "{\"a\":1,}", "[tru]",
        "[truefalse]",
    };
    const SNode *top;
    size_t i;
    for (i = 0; i < X_COUNT(good); ++i)
        x_check(x_reads(good[i]), "strict.h accepts", good[i]);
    for (i = 0; i < X_COUNT(bad); ++i)
        x_check(!x_reads(bad[i]), "strict.h refuses", bad[i]);
    top = s_read(&x_doc, "[\"\\\\n\\\"\",120]", 13);
    x_check(top && top->number == 2 && !strcmp(top->child->text, "\\n\"") &&
                top->child->next->number == 120,
            "strict.h", "values");
    x_check(x_nested(16), "strict.h accepts", "depth 16");
    x_check(!x_nested(17), "strict.h refuses", "depth 17");
    memset(x_got.data, '\n', X_FILE);
    memcpy(x_got.data, "[]", 2);
    x_check(s_read(&x_doc, x_got.data, S_BYTES) != NULL, "strict.h accepts", "256 KiB");
    x_check(!s_read(&x_doc, x_got.data, S_BYTES + 1), "strict.h refuses", "256 KiB and one byte");
}

/* Fields. Each function takes the next value of a walk and makes one check
   for it. The key is NULL in an array. The order of the keys is a part of the
   format, thus a key at a different place is a fault. */

static const SNode *x_next(XWalk *w, const char *key, SKind kind)
{
    static const SNode none = { S_NULL, NULL, "", 0, NULL, NULL };
    const SNode *n = w->at;
    int same = n && n->kind == kind && !n->key == !key && (!key || !strcmp(n->key, key));
    w->at = n ? n->next : NULL;
    return same ? n : &none;
}

static void x_text(XWalk *w, const char *key, const char *want)
{
    const SNode *n = x_next(w, key, S_STRING);
    x_check(n->kind == S_STRING && !strcmp(n->text, want), w->name,
            x_glue(key ? key : "value", " is not ", want, ""));
}

static void x_number(XWalk *w, const char *key, unsigned want)
{
    const SNode *n = x_next(w, key, S_NUMBER);
    x_check(n->kind == S_NUMBER && n->number == want, w->name, key);
}

static void x_flag(XWalk *w, const char *key, int want)
{
    const SNode *n = x_next(w, key, S_BOOL);
    x_check(n->kind == S_BOOL && n->number == (unsigned)want, w->name, key);
}

static void x_open(XWalk *w, const char *key, SKind kind, XWalk *in)
{
    const SNode *n = x_next(w, key, kind);
    in->at = n->child;
    in->name = w->name;
    x_check(n->kind == kind, w->name, x_glue(key ? key : "value", ": key, order or type", "", ""));
}

static void x_close(const XWalk *in, const char *key)
{
    x_check(!in->at, in->name, x_glue(key ? key : "value", " has more values", "", ""));
}

static void x_texts(XWalk *w, const char *key, const char *const *want)
{
    XWalk in;
    x_open(w, key, S_ARRAY, &in);
    for (; *want; ++want)
        x_text(&in, NULL, *want);
    x_close(&in, key);
}

static void x_ref(XWalk *w, const char *key, const XRef *want)
{
    XWalk in;
    x_open(w, key, S_OBJECT, &in);
    if (want->kind)
        x_text(&in, "kind", want->kind);
    if (want->role)
        x_text(&in, "role", want->role);
    x_text(&in, want->role ? "path" : "text", want->text);
    x_close(&in, key);
}

static void x_refs(XWalk *w, const char *key, const XRef *want)
{
    XWalk in;
    x_open(w, key, S_ARRAY, &in);
    for (; want->text; ++want)
        x_ref(&in, NULL, want);
    x_close(&in, key);
}

static void x_env(XWalk *w, const char *const (*want)[2])
{
    XWalk in, pair;
    x_open(w, "env", S_ARRAY, &in);
    for (; (*want)[0]; ++want) {
        x_open(&in, NULL, S_ARRAY, &pair);
        x_text(&pair, NULL, (*want)[0]);
        x_text(&pair, NULL, (*want)[1]);
        x_close(&pair, "env");
    }
    x_close(&in, "env");
}

static void x_action(XWalk *w, const XAction *a, const char *name)
{
    XWalk in;
    x_open(w, NULL, S_OBJECT, &in);
    in.name = x_glue(name, " ", a->name, "");
    x_text(&in, "name", a->name);
    x_number(&in, "rank", a->rank);
    x_texts(&in, "needs", a->needs);
    x_text(&in, "tool", a->tool);
    x_text(&in, "digest", a->digest);
    x_flag(&in, "deterministic", a->deterministic);
    x_ref(&in, "cwd", &a->cwd);
    x_number(&in, "seconds", a->seconds);
    x_number(&in, "stdout_cap", a->out_cap);
    x_number(&in, "stderr_cap", a->err_cap);
    x_env(&in, a->env);
    x_refs(&in, "args", a->args);
    x_refs(&in, "outputs", a->outputs);
    x_close(&in, "action");
}

static void x_lost(XWalk *w)
{
    XWalk in, list;
    size_t f, i;
    x_open(w, "lost", S_OBJECT, &in);
    for (f = 0; f < X_FORMATS; ++f) {
        x_open(&in, x_formats[f], S_ARRAY, &list);
        for (i = 0; i < X_COUNT(x_rows); ++i)
            if (x_rows[i].marks[f] == 'L')
                x_text(&list, NULL, x_rows[i].text);
        x_close(&list, x_formats[f]);
    }
    x_close(&in, "lost");
}

/* The top value of a file. */
static void x_top(const char *path, const char *name, XWalk *w)
{
    x_load(path, &x_got);
    w->at = x_got.ok ? s_read(&x_doc, x_got.data, x_got.n) : NULL;
    w->name = name;
    x_check(w->at != NULL, name, x_got.ok ? x_doc.error : "no file");
}

static void x_graph(const char *path, const XGraph *g)
{
    XWalk top, w, in;
    size_t i;
    x_top(path, path, &top);
    if (!top.at)
        return;
    x_open(&top, NULL, S_OBJECT, &w);
    x_text(&w, "schema", "kiln-graph-v1");
    x_lost(&w);
    x_open(&w, "capacity", S_OBJECT, &in);
    x_number(&in, "rules", g->rules);
    x_number(&in, "workers", g->most_workers);
    x_close(&in, "capacity");
    x_number(&w, "workers", g->workers);
    x_texts(&w, "slots", g->slots);
    x_texts(&w, "unlisted", g->unlisted);
    x_open(&w, "actions", S_ARRAY, &in);
    for (i = 0; i < g->count; ++i)
        x_action(&in, &g->actions[i], path);
    x_close(&in, "actions");
    x_close(&w, "graph");
}

/* A compile database with one entry. */
static void x_compdb(const char *path, const XEntry *want)
{
    XWalk top, list, in;
    x_top(path, path, &top);
    if (!top.at)
        return;
    x_open(&top, NULL, S_ARRAY, &list);
    x_open(&list, NULL, S_OBJECT, &in);
    x_text(&in, "directory", ".");
    x_text(&in, "file", want->file);
    x_texts(&in, "arguments", want->args);
    if (want->output)
        x_text(&in, "output", want->output);
    x_close(&in, "entry");
    x_close(&list, "database");
}

/* The files of the --compdb runs, and the hand-written files: equal bytes do
   not show that a fixture agrees with its plan. */
static void x_fields(const char *folder)
{
    x_graph(x_glue(x_fixtures, "/two.graph.json", "", ""), &x_two);
    x_compdb(x_glue(x_fixtures, "/two.compdb.json", "", ""), &x_two_entry);
    x_graph(x_glue(x_fixtures, "/many.graph.json", "", ""), &x_many);
    x_compdb(x_glue(x_fixtures, "/many.compdb.json", "", ""), &x_many_entry);
    x_graph(x_glue(folder, "/two.json.graph.json", "", ""), &x_two);
    x_compdb(x_glue(folder, "/two.json", "", ""), &x_two_entry);
    x_graph(x_glue(folder, "/many.json.graph.json", "", ""), &x_many);
    x_compdb(x_glue(folder, "/many.json", "", ""), &x_many_entry);
}

/* Six faults that the checks above do not find. twice, cc, sources and both
   have no other run. The table comes by hand from the text of twice.kiln: the
   second action reads the output of the first action two times. */

static const XAction x_twice_actions[] = {
    {
        .name = "a0", .rank = 0, .needs = { NULL },
        .tool = "/usr/bin/cc", .digest = X_DIGEST, .deterministic = 1,
        .cwd = { NULL, "output", "obj/work" },
        .seconds = 10, .out_cap = 4096, .err_cap = 2048,
        .env = { { NULL, NULL } },
        .args = { { "literal", NULL, "-c" }, { "read", "source", "src/a.c" },
                  { "literal", NULL, "-o" }, { "write", "output", "obj/a.o" } },
        .outputs = { { NULL, "output", "obj/a.o" } },
    },
    {
        .name = "a1", .rank = 1, .needs = { "a0", NULL },
        .tool = "/usr/bin/cc", .digest = X_DIGEST, .deterministic = 1,
        .cwd = { NULL, "output", "obj/work" },
        .seconds = 10, .out_cap = 4096, .err_cap = 2048,
        .env = { { NULL, NULL } },
        .args = { { "read", "output", "obj/a.o" }, { "read", "output", "obj/a.o" },
                  { "literal", NULL, "-o" }, { "write", "output", "out/app" } },
        .outputs = { { NULL, "output", "out/app" } },
    },
};
static const XGraph x_twice = {
    .rules = 2, .most_workers = 1, .workers = 1,
    .slots = { "a1", "a0", NULL }, .unlisted = { "a1", NULL },
    .count = X_COUNT(x_twice_actions), .actions = x_twice_actions,
};

/* This plan has a discover argument and two outputs. The reason discovery is
   before many-outputs in the table of refusals. */
static const XRefusal x_two_reasons = { "both", "discovery" };

/* The count of part in a file, or -1 with no file. */
static int x_times(const char *path, const char *part)
{
    const char *at;
    int n = 0;
    x_load(path, &x_got);
    if (!x_got.ok)
        return -1;
    for (at = strstr(x_got.data, part); at; at = strstr(at + strlen(part), part))
        ++n;
    return n;
}

/* line is the complete build line or rule line of the second action. */
static void x_twice_tool(const XTool *t, const char *line, const char *folder)
{
    const char *name = x_run_name(folder, "twice", t->form);
    const char *out = x_glue(folder, "/twice", t->end, "");
    x_tool_good(t, "twice", "twice", folder);
    x_check(x_times(out, line) == 1, name, "a repeated input is one time in the input list");
    x_check(x_times(out, " && /bin/cp output/obj/a.o ") == 1, name,
            "a repeated input has one /bin/cp");
}

/* A plan with no compile action. why is the cause. */
static void x_no_entry(const char *plan, const char *why, const char *folder)
{
    x_good(plan, plan, folder, "--compdb");
    x_load(x_glue(folder, "/", plan, ".json"), &x_got);
    x_check(x_is(&x_got, "[]\n"), x_run_name(folder, plan, "--compdb"),
            x_glue("the database is not []: ", why, "", ""));
}

/* out is an empty folder in the folder in. The first file, OUT.graph.json, is
   good. The second file, OUT, cannot be written. */
static void x_out_folder(const char *in, const char *out)
{
    const char *name = "--compdb, OUT is a folder";
    x_build("two", "all", out, "--compdb", NULL);
    x_write_error(name, "--compdb");
    x_check(!x_names(out, ""), name, "OUT is still an empty folder");
    x_check(x_exists(x_glue(out, ".graph.json", "", "")), name, "the graph is written first");
    x_same(name, x_glue(out, ".graph.json", "", ""),
           x_glue(x_fixtures, "/two.graph.json", "", ""));
    x_check(!x_names(in, ".kiln-"), name, "no temporary name stays");
}

static void x_graph_folder(const char *folder)
{
    const char *name = "--compdb, OUT.graph.json is a folder";
    const char *out = x_glue(folder, "/blocked", "", "");
    const char *side = x_glue(out, ".graph.json", "", "");
    x_need(!mkdir(side, 0700), "create the graph folder");
    x_put(out, X_OLD);
    x_build("two", "all", out, "--compdb", NULL);
    x_write_error(name, "--compdb");
    x_load(out, &x_got);
    x_check(x_is(&x_got, X_OLD), name, "old OUT stays");
    x_check(!x_names(side, ""), name, "graph is still an empty folder");
    x_check(!x_names(folder, ".kiln-"), name, "no temporary name stays");
}

static void x_gaps(void)
{
    const char *folder = x_folder("gaps");
    unsigned checks = x_checks, failed = x_failed;
    x_good("twice", "twice", folder, "--graph");
    x_graph(x_glue(x_fixtures, "/twice.graph.json", "", ""), &x_twice);
    x_graph(x_glue(folder, "/twice.json", "", ""), &x_twice);
    x_twice_tool(&x_ninja, "\nbuild output/out/app: kiln output/obj/a.o | bin/usr/bin/cc\n",
                 folder);
    x_twice_tool(&x_make, "\noutput/out/app: output/obj/a.o bin/usr/bin/cc\n", folder);
    x_no_entry("cc", "a.cc does not end in .c", folder);
    x_no_entry("sources", "the action has two .c inputs", folder);
    x_out_folder(folder, x_folder("gaps/folder.json"));
    x_graph_folder(folder);
    x_tool_refused(&x_make, &x_two_reasons, folder);
    printf("gaps: %u checks, %u failed\n", x_checks - checks, x_failed - failed);
}

/* The number of the refused action. slots is the line of the JSON graph.
   late: the refused action is in slot 0. The two other slots have equal actions,
   and these are a0. Thus the number is 1: it is not the slot, and it does not
   count an equal action two times.
   early: a0 has the reason pack, and a1 has reserved-root. reserved-root is
   first in the table of refusals, but a0 is first in the export order.
   capital: the root is `.Kiln`. */
static const struct { XRefusal refusal; const char *action, *slots; } x_orders[] = {
    { { "late", "reserved-root" }, "1", "\n\"slots\":[\"a1\",\"a0\",\"a0\"],\n" },
    { { "early", "pack" }, "0", "\n\"slots\":[\"a1\",\"a0\"],\n" },
    { { "capital", "reserved-root" }, "0", "\n\"slots\":[\"a0\"],\n" },
};

static void x_order(void)
{
    static const XTool *const tools[] = { &x_ninja, &x_make, &x_nix };
    const char *folder = x_folder("order");
    unsigned checks = x_checks, failed = x_failed;
    size_t i, t;
    for (i = 0; i < X_COUNT(x_orders); ++i) {
        const XRefusal *r = &x_orders[i].refusal;
        const char *name = x_glue(r->plan, " --graph", "", "");
        const char *graph = x_glue(folder, "/", r->plan, ".graph");
        x_build(r->plan, "all", graph, "--graph", NULL);
        x_accepted(name, "--graph");
        x_check(x_times(graph, x_orders[i].slots) == 1, name, "slots");
        for (t = 0; t < X_COUNT(tools); ++t)
            x_tool_refused_at(tools[t], r, x_orders[i].action, folder);
        x_refused(r->plan, r->reason, x_orders[i].action, folder);
    }
    printf("order: %u checks, %u failed\n", x_checks - checks, x_failed - failed);
}

/* A FILE that does not check. Each FILE has the text x_byte_top, a value,
   x_byte_mid, a literal and x_byte_end. A FILE with printable bytes is good in
   each format, thus the byte is the cause of the refusal. */
static const char x_byte_top[] =
    "def src : Root := sourceRoot \"src\"\n"
    "def obj : Root := outputRoot \"obj\"\n"
    "def mainC : Loc src := loc src \"a.c\"\n"
    "def mainO : Loc obj := loc obj \"a.o\"\n"
    "def h : Digest := digest \"" X_DIGEST "\"\n"
    "tool show : Tool := program \"/tools/show\" h true\n"
    "def opts : Settings := settings (loc obj \"work\") (limits 10 4096 4096) "
    "(cons (binding \"TEXT\" \"";
static const char x_byte_mid[] =
    "\") nil)\n"
    "rule mark : Rule := action (command show opts (cons (literal \"";
static const char x_byte_end[] =
    "\") (cons (readArg mainC) (cons (writeArg mainO) nil)))) (cons (output mainO) nil)\n"
    "target all : Graph 1 1 := graph 1 (cons mark nil)\n";

/* The first two have an escape of the language. The others have the byte. */
static const struct { const char *name, *value, *literal; } x_bytes[] = {
    { "literal-tab", "a b", "a\\tb" },
    { "value-line-feed", "a\\nb", "a b" },
    { "literal-7f", "a b", "a\x7f" "b" },
    { "literal-80", "a b", "a\x80" "b" },
    { "value-e-acute", "a\xc3\xa9" "b", "a b" },
};

static const char *x_byte_plan(const char *name, const char *value, const char *literal)
{
    const char *file = x_glue(x_work, "/bytes/", name, ".kiln");
    x_put(file, x_glue(x_byte_top, value, x_byte_mid, x_glue(literal, x_byte_end, "", "")));
    return file;
}

static void x_byte_run(const char *file, const char *out, const char *form)
{
    const char *words[] = { "build", file, "all", "-o", out, form, NULL };
    x_run(words);
}

/* The reply to --c99 is in x_first. want is the content of OUT, or NULL if there
   is no old OUT. All runs of one FILE have the same OUT. */
static void x_unchecked(const char *file, const char *folder, const char *form, const char *want)
{
    const char *name = x_run_name(folder, want ? "old OUT" : "no old OUT", form);
    const char *out = x_glue(folder, "/out", "", "");
    x_byte_run(file, out, form);
    x_exit(name, x_first.status);
    x_check(x_equal(&x_reply.out, &x_first.out), name, "stdout of --c99");
    x_check(x_equal(&x_reply.err, &x_first.err), name, "stderr of --c99");
    x_check(x_names(folder, "") == (want != NULL), name, "no new file");
    x_load(out, &x_got);
    x_check(want ? x_is(&x_got, want) : !x_got.ok, name, "OUT does not change");
}

/* This changes x_first, thus it comes after the last x_unknown_as. */
static void x_unprintable(void)
{
    unsigned checks = x_checks, failed = x_failed;
    const char *file, *folder, *form;
    size_t i, f;
    x_folder("bytes");
    folder = x_folder("bytes/printable");
    file = x_byte_plan("printable", "a b", "a b");
    for (f = 0; f < X_FORMATS; ++f) {
        form = x_glue("--", x_formats[f], "", "");
        x_byte_run(file, x_glue(folder, "/", x_formats[f], ""), form);
        x_accepted(x_run_name(folder, "good", form), form);
    }
    for (i = 0; i < X_COUNT(x_bytes); ++i) {
        folder = x_folder(x_glue("bytes/", x_bytes[i].name, "", ""));
        file = x_byte_plan(x_bytes[i].name, x_bytes[i].value, x_bytes[i].literal);
        x_byte_run(file, x_glue(folder, "/out", "", ""), "--c99");
        x_first = x_reply;
        x_check(x_first.status == 1, x_bytes[i].name, "--c99 exits 1");
        x_check(x_first.err.ok && x_first.err.n && strncmp(x_first.err.data, "usage: ", 7),
                x_bytes[i].name, "--c99 gives a diagnostic");
        x_check(!x_names(folder, ""), x_bytes[i].name, "--c99 writes no file");
        for (f = 0; f < X_FORMATS; ++f)
            x_unchecked(file, folder, x_glue("--", x_formats[f], "", ""), NULL);
        x_put(x_glue(folder, "/out", "", ""), X_OLD);
        for (f = 0; f < X_FORMATS; ++f)
            x_unchecked(file, folder, x_glue("--", x_formats[f], "", ""), X_OLD);
    }
    printf("unprintable: %u checks, %u failed\n", x_checks - checks, x_failed - failed);
}

int main(int argc, char **argv)
{
    const char *one, *two, *folder;
    if (argc != 4) {
        fprintf(stderr, "usage: export-test LANGC FIXTURES WORK\n");
        return 2;
    }
    x_langc = argv[1];
    x_fixtures = argv[2];
    x_work = argv[3];
    x_out = x_glue(x_work, "/stdout.txt", "", "");
    x_err = x_glue(x_work, "/stderr.txt", "", "");
    x_reader();
    one = x_folder("one");
    two = x_folder("two");
    x_exports(one, two);
    x_stored();
    folder = x_folder("split");
    x_good("split", "two", folder, "--graph");
    x_good("split", "two", folder, "--compdb");
    folder = x_folder("refused");
    x_refused("pack", "pack", "0", folder);
    if (x_exists(x_plan("reserved")))
        x_refused("reserved", "reserved-root", "0", folder);
    x_words(x_folder("words"));
    x_absent("--graph");
    x_absent("--compdb");
    folder = x_folder("target");
    x_unknown(folder);
    x_fields(one);
    x_tool(&x_ninja, folder);
    x_tool(&x_make, folder);
    x_tool(&x_nix, folder);
    x_gaps();
    x_order();
    x_unprintable();
    printf("export: %u checks, %u failed\n", x_checks, x_failed);
    return x_failed != 0;
}
