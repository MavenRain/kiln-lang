/* The cases of langc build --session. The working directory is the tree and
   the first argument is its build directory. Each case has a work directory
   and a twin. The twin gets the same commands without --session, and its
   output is the first part of the output that the case must give. More
   arguments are names of rows or of usage errors. Then only these run. With the
   word `twins` before the names of rows, only the twins run. That is a check of
   the rows and of the build files. It is not a pass of a row. */
#include "harness.h"
#include "edit.h"
#include "entries.h"
#include "session_cases.h"

#define COUNT(a) (sizeof(a)/sizeof((a)[0]))
#define ACTIONS_DIR "output/.kiln/actions"
#define LINKS_DIR "output/.kiln/links"
#define SESSIONS_DIR "output/.kiln/sessions"
#define RECORDS_DIR "records" /* DIR of langc verify. Only langc writes in it */

enum { SHOWN = 160, SHOWN_CONTROL = 700, SOURCES = 9, FULL = 9 };
/* A target with a proof has two actions, if its row gives no other number. The
   sizes are those of SESSION.md. */
enum { ACTIONS = 2, LINK_SIZE = 204, S9_CAP = 32768, PROOF_CAP = 7227904 };
/* The end of an S9 statement: three option words, two words for each slot and
   four digests. */
enum { SLOTS = 8, S9_TAIL = 12 + 8*SLOTS + 128 };

static char langc[S12_PATH], root[S12_PATH];
static int root_fd = -1;
static Blob tool, tool2;

typedef struct {
    char run[65];
    char session[65]; /* the digest of the statement. Empty: no proof */
    char proof[65];   /* the digest of the proof file */
} Session;

/* What is known of the work directory of a row after its last step. */
typedef struct {
    const char *work;
    Session seen[STEPS];
    unsigned count;
    unsigned keys;         /* the number of actions in each statement */
    size_t proof_bytes;    /* the length of each proof file. 0: not tested */
    unsigned maker[SLOTS]; /* the index in `seen` of the maker of the link entry */
    Entries links;
} Track;

/* The build files. Each one is the tool, then a head, then its rules. */

static const char head_text[] =
    "\ndef src : Root := sourceRoot \"src\"\n"
    "def out : Root := outputRoot \"obj\"\n"
    "def s1 : Loc src := loc src \"1.c\"\n"
    "def s2 : Loc src := loc src \"2.c\"\n"
    "def x : Loc out := loc out \"a.o\"\n"
    "def y : Loc out := loc out \"b.o\"\n"
    "def opts : Settings := settings (loc out \"work\") (limits 30 1024 512)"
    " (cons (binding \"LANG\" \"C\") nil)\n";

static const char graph_text[] =
    "def s3 : Loc src := loc src \"3.c\"\n"
    "def s4 : Loc src := loc src \"4.c\"\n"
    "def s5 : Loc src := loc src \"5.c\"\n"
    "def s6 : Loc src := loc src \"6.c\"\n"
    "def s7 : Loc src := loc src \"7.c\"\n"
    "def s8 : Loc src := loc src \"8.c\"\n"
    "def s9 : Loc src := loc src \"9.c\"\n"
    "def gone : Loc src := loc src \"gone.h\"\n"
    "def z : Loc out := loc out \"c.o\"\n"
    "rule a : Rule := action (command cc opts (cons (readArg s1)"
    " (cons (writeArg x) nil))) (cons (output x) nil)\n"
    "rule b : Rule := action (command cc opts (cons (readArg s2)"
    " (cons (writeArg y) nil))) (cons (output y) nil)\n"
    "rule fails : Rule := action (command cc opts (cons (literal \"fail\")"
    " (cons (readArg s2) (cons (writeArg y) nil)))) (cons (output y) nil)\n"
    "rule waits : Rule := action (command cc opts (cons (literal \"wait\")"
    " (cons (readArg s1) (cons (writeArg z) nil)))) (cons (output z) nil)\n"
    "rule leaks : Rule := action (command cc opts (cons (literal \"leak\")"
    " (cons (readArg s1) (cons (writeArg z) nil)))) (cons (output z) nil)\n"
    "rule omits : Rule := action (command cc opts (cons (literal \"omit\")"
    " (cons (readArg s1) (cons (writeArg z) nil)))) (cons (output z) nil)\n"
    "rule seeks : Rule := action (command cc opts (cons (literal \"headers\")"
    " (cons (readArg s1) (cons (discoverArg gone) (cons (writeArg z) nil)))))"
    " (cons (output z) nil)\n"
    "rule nina : Rule := action (command cc opts (cons (readArg s1) (cons (readArg s2)"
    " (cons (readArg s3) (cons (writeArg x) nil))))) (cons (output x) nil)\n"
    "rule ninb : Rule := action (command cc opts (cons (readArg s4) (cons (readArg s5)"
    " (cons (readArg s6) (cons (writeArg y) nil))))) (cons (output y) nil)\n"
    "rule ninc : Rule := action (command cc opts (cons (readArg s7) (cons (readArg s8)"
    " (cons (readArg s9) (cons (writeArg z) nil))))) (cons (output z) nil)\n"
    "target one : Graph 1 1 := graph 1 (cons a nil)\n"
    "target two : Graph 2 1 := graph 1 (cons a (cons b nil))\n"
    "target broken : Graph 2 1 := graph 1 (cons a (cons fails nil))\n"
    "target paused : Graph 1 1 := graph 1 (cons waits nil)\n"
    "target undeclared : Graph 1 1 := graph 1 (cons leaks nil)\n"
    "target omitted : Graph 1 1 := graph 1 (cons omits nil)\n"
    "target absent : Graph 1 1 := graph 1 (cons seeks nil)\n"
    "target nine : Graph 3 1 := graph 1 (cons nina (cons ninb (cons ninc nil)))\n";

static const char cycle_text[] =
    "rule a : Rule := action (command cc opts (cons (readArg y)"
    " (cons (writeArg x) nil))) (cons (output x) nil)\n"
    "rule b : Rule := action (command cc opts (cons (readArg x)"
    " (cons (writeArg y) nil))) (cons (output y) nil)\n"
    "target two : Graph 2 1 := graph 1 (cons a (cons b nil))\n";

static const char twice_text[] =
    "rule a : Rule := action (command cc opts (cons (readArg s1)"
    " (cons (writeArg x) nil))) (cons (output x) nil)\n"
    "rule b : Rule := action (command cc opts (cons (readArg s2)"
    " (cons (writeArg x) nil))) (cons (output x) nil)\n"
    "target two : Graph 2 1 := graph 1 (cons a (cons b nil))\n";

/* The rules b and c read the output of a, and d reads the outputs of b and c. */
static const char diamond_text[] =
    "def z : Loc out := loc out \"c.o\"\n"
    "def w : Loc out := loc out \"d.o\"\n"
    "rule a : Rule := action (command cc opts (cons (readArg s1)"
    " (cons (writeArg x) nil))) (cons (output x) nil)\n"
    "rule b : Rule := action (command cc opts (cons (readArg x) (cons (readArg s2)"
    " (cons (writeArg y) nil)))) (cons (output y) nil)\n"
    "rule c : Rule := action (command cc opts (cons (readArg x)"
    " (cons (writeArg z) nil))) (cons (output z) nil)\n"
    "rule d : Rule := action (command cc opts (cons (readArg y) (cons (readArg z)"
    " (cons (writeArg w) nil)))) (cons (output w) nil)\n"
    "target all : Graph 4 1 := graph 1 (cons a (cons b (cons c (cons d nil))))\n";

/* The two rules have the same key, so the graph has one action. */
static const char alias_text[] =
    "rule a : Rule := action (command cc opts (cons (readArg s1)"
    " (cons (writeArg x) nil))) (cons (output x) nil)\n"
    "rule other : Rule := action (command cc opts (cons (readArg s1)"
    " (cons (writeArg x) nil))) (cons (output x) nil)\n"
    "target all : Graph 2 1 := graph 1 (cons a (cons other nil))\n";

/* The head of LIMIT and NINE. */
static const char limit_head[] =
    "\ndef src : Root := sourceRoot \"src\"\n"
    "def out : Root := outputRoot \"obj\"\n"
    "def opts : Settings := settings (loc out \"work\") (limits 30 1024 512) nil\n"
    "def s0 : Loc src := loc src \"1.c\"\n"
    "def s1 : Loc src := loc src \"2.c\"\n"
    "def s2 : Loc src := loc src \"3.c\"\n"
    "def s3 : Loc src := loc src \"4.c\"\n"
    "def s4 : Loc src := loc src \"5.c\"\n"
    "def s5 : Loc src := loc src \"6.c\"\n"
    "def s6 : Loc src := loc src \"7.c\"\n"
    "def x0 : Loc out := loc out \"0.o\"\n"
    "def x1 : Loc out := loc out \"1.o\"\n"
    "def x2 : Loc out := loc out \"2.o\"\n"
    "def x3 : Loc out := loc out \"3.o\"\n"
    "def x4 : Loc out := loc out \"4.o\"\n"
    "def x5 : Loc out := loc out \"5.o\"\n"
    "def x6 : Loc out := loc out \"6.o\"\n"
    "def x7 : Loc out := loc out \"7.o\"\n"
    "def x8 : Loc out := loc out \"8.o\"\n";

/* A rule that reads the source `from` and writes the output `to`. */
#define ONE_RULE(name, from, to) \
    "rule " name " : Rule := action (command cc opts (cons (readArg " from ")" \
    " (cons (writeArg " to ") nil))) (cons (output " to ") nil)\n"

/* Eight rules that read the same source. */
#define SAME_RULES \
    ONE_RULE("samea", "s0", "x0") ONE_RULE("sameb", "s0", "x1") \
    ONE_RULE("samec", "s0", "x2") ONE_RULE("samed", "s0", "x3") \
    ONE_RULE("samee", "s0", "x4") ONE_RULE("samef", "s0", "x5") \
    ONE_RULE("sameg", "s0", "x6") ONE_RULE("sameh", "s0", "x7")

static const char limit_text[] =
    SAME_RULES
    ONE_RULE("owna", "s0", "x0") ONE_RULE("ownb", "s1", "x1")
    ONE_RULE("ownc", "s2", "x2") ONE_RULE("ownd", "s3", "x3")
    ONE_RULE("owne", "s4", "x4") ONE_RULE("ownf", "s5", "x5")
    ONE_RULE("owng", "s6", "x6")
    "target same8 : Graph 8 1 := graph 1 (cons samea (cons sameb (cons samec"
    " (cons samed (cons samee (cons samef (cons sameg (cons sameh nil))))))))\n"
    "target own6 : Graph 6 1 := graph 1 (cons owna (cons ownb (cons ownc"
    " (cons ownd (cons owne (cons ownf nil))))))\n"
    "target own7 : Graph 7 1 := graph 1 (cons owna (cons ownb (cons ownc"
    " (cons ownd (cons owne (cons ownf (cons owng nil)))))))\n";

/* The bound of the graph is 9, so the checker refuses the bound itself and does
   not compare it with the number of rules. */
static const char slots_text[] =
    SAME_RULES
    ONE_RULE("samei", "s0", "x8")
    "target same9 : Graph 9 1 := graph 1 (cons samea (cons sameb (cons samec"
    " (cons samed (cons samee (cons samef (cons sameg (cons sameh (cons samei nil)))))))))\n";

/* Files and directories. */

static int folder(const char *dir, const char *name, unsigned mode)
{
    char path[S12_PATH];
    return path_join(path, sizeof(path), dir, name)
        && (!mkdir(path, (mode_t)mode) || setup_fault("cannot make the directory", path));
}

static int file_put(const char *dir, const char *name, const Blob *b, unsigned mode)
{
    char path[S12_PATH];
    return path_join(path, sizeof(path), dir, name)
        && (entry_remove(AT_FDCWD, path) || setup_fault("cannot remove", path))
        && file_make(AT_FDCWD, path, b, mode);
}

/* Remove a tree that the test made. Never follow a link. */
static int tree_remove(const char *path)
{
    char next[S12_PATH];
    struct stat st;
    const char *name;
    DIR *d;
    int ok = 1;
    if (lstat(path, &st))
        return errno == ENOENT;
    if (!S_ISDIR(st.st_mode))
        return !unlink(path);
    if (chmod(path, 0700) || !(d = opendir(path)))
        return 0;
    while ((name = next_name(d, &ok)))
        ok = path_join(next, sizeof(next), path, name) && tree_remove(next) && ok;
    return !closedir(d) && ok && !rmdir(path);
}

/* The work directory. */

static int source_write(const char *work, unsigned index, const char *text)
{
    char name[64];
    Blob b;
    snprintf(name, sizeof(name), "source/src/%u.c", index);
    b.p = (unsigned char *)text;
    b.n = strlen(text);
    return file_put(work, name, &b, 0600);
}

/* Version 0 of a source has no bytes. */
static int source_put(const char *work, unsigned index, unsigned version)
{
    char text[64];
    snprintf(text, sizeof(text), "int s%u = %u;\n", index, version);
    return source_write(work, index, version ? text : "");
}

static int sources_put(const char *work, unsigned version)
{
    unsigned i;
    int ok = 1;
    for (i = 1; ok && i <= SOURCES; ++i)
        ok = source_put(work, i, version);
    return ok;
}

static int work_make(char *work, const char *name)
{
    return path_join(work, S12_PATH, root, name) && folder(root, name, 0700)
        && folder(work, "bin", 0700) && folder(work, "bin/tools", 0700)
        && folder(work, "source", 0700) && folder(work, "source/src", 0700)
        && folder(work, "output", 0700) && file_put(work, "bin/tools/cc", &tool, 0700)
        && sources_put(work, 1);
}

static int file_text(const char *name, const Blob *program, const char *head, const char *rules)
{
    char hex[65], line[256];
    Blob b = {NULL, 0};
    int ok;
    sha3_256(hex, program->p, program->n);
    snprintf(line, sizeof(line),
             "def h : Digest := digest \"%.64s\"\n"
             "tool cc : Tool := program \"/tools/cc\" h true\n", hex);
    ok = blob_add(&b, line, strlen(line)) && blob_add(&b, head, strlen(head))
      && blob_add(&b, rules, strlen(rules))
      && file_put(root, name, &b, 0600);
    blob_free(&b);
    return ok;
}

static int world_make(const char *build)
{
    char name[64];
    int ok;
    snprintf(name, sizeof(name), "s12sb.%ld", (long)getpid());
    ok = path_join(langc, sizeof(langc), build, "langc")
      && path_join(root, sizeof(root), build, "test-tool")
      && file_read(AT_FDCWD, root, &tool)
      && path_join(root, sizeof(root), build, "test-tool2")
      && file_read(AT_FDCWD, root, &tool2);
    root[0] = 0;
    ok = ok && folder(build, name, 0700) && path_join(root, sizeof(root), build, name);
    root_fd = ok ? open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC) : -1;
    ok = ok && (root_fd >= 0 || setup_fault("cannot open", root))
      && file_text(GRAPH, &tool, head_text, graph_text)
      && file_text(CYCLE, &tool, head_text, cycle_text)
      && file_text(TWICE, &tool, head_text, twice_text)
      && file_text(DIAMOND, &tool, head_text, diamond_text)
      && file_text(DIAMOND2, &tool2, head_text, diamond_text)
      && file_text(ALIAS, &tool, head_text, alias_text)
      && file_text(LIMIT, &tool, limit_head, limit_text)
      && file_text(NINE, &tool, limit_head, slots_text);
    return ok;
}

static void world_remove(void)
{
    if (root_fd >= 0)
        close(root_fd);
    if (root[0] && !tree_remove(root))
        printf("note: cannot remove %s\n", root);
    blob_free(&tool);
    blob_free(&tool2);
}

/* Commands. */

/* Without a file the mark is the first byte of the output. */
static int mark_there(const char *mark)
{
    struct stat st;
    return mark ? !path_absent(mark) : !fstatat(root_fd, "stop.out", &st, 0) && st.st_size > 0;
}

/* As command_child, but the output is open for reading only: each write fails. */
static void lost_child(char **argv)
{
    char *env[] = {NULL};
    int x = open("/dev/null", O_RDONLY | O_CLOEXEC);
    int y = openat(root_fd, "stop.out", O_RDONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    int z = openat(root_fd, "stop.err", O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    setpgid(0, 0);
    if (x < 3 || y < 3 || z < 3 || dup2(x, 0) != 0 || dup2(y, 1) != 1 || dup2(z, 2) != 2)
        _exit(126);
    execve(argv[0], argv, env);
    _exit(127);
}

/* As command_run, but send SIGINT to the command when the mark is there. A lost
   output stays empty, so without a file there is then no signal. */
static int command_stop(char **argv, const char *mark, int lost, unsigned limit_ms, Outcome *r)
{
    struct timespec from, nap = {0, 2000000};
    int status = 0, sent = 0, ok;
    pid_t pid, got = 0;
    memset(r, 0, sizeof(*r));
    clock_gettime(CLOCK_MONOTONIC, &from);
    pid = fork();
    if (pid < 0)
        return setup_fault("cannot fork", argv[0]);
    if (!pid && lost)
        lost_child(argv);
    if (!pid)
        command_child(root_fd, argv, NULL, "stop.out", "stop.err");
    setpgid(pid, pid);
    while (!got) {
        got = waitpid(pid, &status, WNOHANG);
        if (got < 0 && errno == EINTR)
            got = 0;
        if (!got && !sent && mark_there(mark))
            sent = !kill(pid, SIGINT);
        if (!got && elapsed_ms(&from) > (long)limit_ms) {
            r->late = 1;
            kill(-pid, SIGKILL);
            got = waitpid(pid, &status, 0);
        }
        if (!got)
            nanosleep(&nap, NULL);
    }
    if (got != pid)
        return setup_fault("cannot wait", argv[0]);
    r->code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    r->signal = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
    ok = r->code == 126 || r->code == 127 ? setup_fault("the command did not start", argv[0]) : 1;
    ok = file_read(root_fd, "stop.out", &r->out) && file_read(root_fd, "stop.err", &r->err) && ok;
    return entry_remove(root_fd, "stop.out") && entry_remove(root_fd, "stop.err") && ok;
}

typedef struct {
    const char *file;
    const char *target;
    const char *mark;
    int stop_output;
    int lost;
    int args;
    unsigned limit_ms;
} Command;

typedef struct {
    char file[S12_PATH];
    char *argv[12];
    int n;
} Args;

/* langc --root WORK build [--session] [--force] [--check-det] [--keep-going]
   [--events] FILE TARGET, the order of docs/SESSION.md. */
static int args_make(Args *a, const Command *c, const char *work)
{
    a->n = 0;
    if (!path_join(a->file, S12_PATH, root, c->file))
        return 0;
    a->argv[a->n++] = langc;
    a->argv[a->n++] = "--root";
    a->argv[a->n++] = (char *)work;
    a->argv[a->n++] = "build";
    if (c->args & ARG_SESSION)
        a->argv[a->n++] = "--session";
    if (c->args & ARG_FORCE)
        a->argv[a->n++] = "--force";
    if (c->args & ARG_DET)
        a->argv[a->n++] = "--check-det";
    if (c->args & ARG_KEEP)
        a->argv[a->n++] = "--keep-going";
    if (c->args & ARG_EVENTS)
        a->argv[a->n++] = "--events";
    a->argv[a->n++] = a->file;
    a->argv[a->n++] = (char *)c->target;
    a->argv[a->n] = NULL;
    return 1;
}

static int build_run(const char *work, const Command *c, Outcome *r)
{
    char mark[S12_PATH];
    Args a;
    memset(r, 0, sizeof(*r));
    if (!args_make(&a, c, work)
        || !path_join(mark, sizeof(mark), work, c->mark ? c->mark : "none"))
        return 0;
    return c->mark || c->stop_output || c->lost
         ? command_stop(a.argv, c->mark ? mark : NULL, c->lost, c->limit_ms, r)
         : command_run(root_fd, a.argv, NULL, "run", c->limit_ms, r);
}

/* Messages. */

static void head_print(const char *label, const Blob *b, size_t cap)
{
    size_t i, n = b->n < cap ? b->n : cap;
    printf("  %s: ", label);
    for (i = 0; i < n; ++i)
        putchar(b->p[i] >= 32 && b->p[i] < 127 ? b->p[i] : ' ');
    putchar('\n');
}

static void outcome_print(const char *who, const Outcome *r, size_t cap)
{
    printf("  %s: exit %d, signal %d%s\n", who, r->code, r->signal,
           r->late ? ", stopped at the time limit" : "");
    head_print("out", &r->out, cap);
    head_print("err", &r->err, cap);
}

/* A build that prepares a case. It must be good. */
static int plain_build(const char *work, const char *file, const char *target, size_t cap)
{
    Command c;
    Outcome r;
    int ok;
    memset(&c, 0, sizeof(c));
    c.file = file;
    c.target = target;
    c.limit_ms = FAST_MS;
    ok = build_run(work, &c, &r);
    if (ok && r.code) {
        outcome_print("plain build", &r, cap);
        errno = 0;
        ok = setup_fault("the plain build is not good", target);
    }
    outcome_free(&r);
    return ok;
}

/* The action entries and the link entries. */

static int entry_in(const Entries *e, const char *name, const Blob *bytes)
{
    unsigned i;
    int found = 0;
    for (i = 0; i < e->count; ++i)
        found = found || (!strcmp(e->name[i], name) && blob_same(&e->bytes[i], bytes));
    return found;
}

static int entries_stay(const char *work, const Entries *before)
{
    Entries now;
    unsigned i;
    int ok = entries_read(work, ACTIONS_DIR, &now) && before->count > 0;
    for (i = 0; ok && i < before->count; ++i)
        ok = entry_in(&now, before->name[i], &before->bytes[i]);
    entries_free(&now);
    return ok;
}

/* The preparations. */

static int prepare_full(const char *work)
{
    Entries e;
    unsigned v;
    int ok = 1;
    for (v = 1; ok && v <= FULL; ++v)
        ok = source_put(work, 1, v) && plain_build(work, GRAPH, "one", SHOWN);
    ok = ok && source_put(work, 1, FULL + 1);
    e.count = 0;
    ok = ok && entries_read(work, ACTIONS_DIR, &e)
      && (e.count == FULL || setup_fault("not nine entries", work));
    entries_free(&e);
    return ok;
}

/* All actions must run again, so all sources get new bytes. */
static int prepare_locked(const char *work, const Row *row, const char *name)
{
    return plain_build(work, row->file, row->target, SHOWN) && sources_put(work, 2)
        && folder(work, name, 0500);
}

static int prepare(const char *work, const Row *row)
{
    switch (row->prep) {
    case PREP_NONE:
        return 1;
    case PREP_EMPTY:
        return source_put(work, 1, 0);
    case PREP_PLAIN:
        return plain_build(work, row->file, row->target, SHOWN);
    case PREP_FULL:
        return prepare_full(work);
    case PREP_SESSIONS:
        return prepare_locked(work, row, "output/.kiln/sessions");
    case PREP_LINKS:
        return prepare_locked(work, row, "output/.kiln/links");
    }
    return setup_fault("unknown preparation", row->name);
}

/* Bytes and text. */

/* The 32 bytes of 64 hex digits. The contract does not give the case of the
   digits in the name of a link entry, so each case is good here. */
static int hex_bytes(const char *hex, unsigned char *out)
{
    unsigned i, digit;
    int ok = strlen(hex) == 64;
    memset(out, 0, 32);
    for (i = 0; ok && i < 64; ++i) {
        digit = hex_digit(hex[i] >= 'A' && hex[i] <= 'F' ? hex[i] + 32 : hex[i]);
        ok = digit < 16;
        out[i/2] = (unsigned char)(out[i/2]*16 + digit);
    }
    return ok;
}

static void hash_text(char *out, const Blob *b)
{
    sha3_256(out, b->p, b->n);
    out[64] = 0;
}

/* The caller knows that the four bytes are there. */
static size_t word_at(const Blob *b, size_t off)
{
    const unsigned char *p = b->p + off;
    return (size_t)p[0] | (size_t)p[1] << 8 | (size_t)p[2] << 16 | (size_t)p[3] << 24;
}

/* The number of times that the bytes have the text. */
static int text_count(const Blob *b, const char *text)
{
    const size_t m = strlen(text);
    size_t i;
    int found = 0;
    for (i = 0; i + m <= b->n; ++i)
        found += !memcmp(b->p + i, text, m);
    return found;
}

/* Step over the text if it is there. */
static int text_take(const char **at, const char *want)
{
    size_t n = strlen(want);
    int ok = !strncmp(*at, want, n);
    *at += ok ? n : 0;
    return ok;
}

/* Step over 64 lower case hex digits. */
static int hex_take(const char **at, char *out)
{
    unsigned i = 0;
    while (i < 64 && hex_digit((*at)[i]) < 16)
        ++i;
    if (i < 64)
        return 0;
    memcpy(out, *at, 64);
    out[64] = 0;
    *at += 64;
    return 1;
}

/* The first status in the build reply is that of the run. The later ones are
   those of the slots. */
static int status_of(const Blob *reply, char *out, size_t size)
{
    static const char word[] = "\"status\":\"";
    size_t i = 0, k = 0, m = sizeof(word) - 1;
    while (i + m < reply->n && memcmp(reply->p + i, word, m))
        ++i;
    for (i += m; i < reply->n && reply->p[i] != '"' && k + 1 < size; ++i)
        out[k++] = (char)reply->p[i];
    out[k] = 0;
    return k > 0 && i < reply->n && reply->p[i] == '"';
}

/* The checks. Each one gives NULL or the reason of the failure. */

/* Read a file that langc must make. Its absence is a failure of the row and
   not a setup fault. */
static int made_read(const char *work, const char *run, const char *kind, Blob *out)
{
    char name[160], path[S12_PATH];
    int ok;
    snprintf(name, sizeof(name), SESSIONS_DIR "/%s.%s", run, kind);
    ok = path_join(path, sizeof(path), work, name) && file_read(AT_FDCWD, path, out);
    if (!ok)
        fault[0] = 0;
    return ok;
}

static int slot_hit(Links links, size_t slot)
{
    switch (links) {
    case LINKS_SAME:
    case LINKS_NEW:
    case LINKS_ADDED:
        return 0;
    case LINKS_USED:
        return 1;
    case LINKS_MIXED:
        return !slot;
    case LINKS_CUT:
        return slot != 1;
    }
    return 0;
}

/* The number of hits before this slot. For a hit it is the index of its link. */
static size_t hits_before(Links links, size_t slot)
{
    size_t i, hits = 0;
    for (i = 0; i < slot; ++i)
        hits += slot_hit(links, i) ? 1 : 0;
    return hits;
}

/* One link of a statement, 72 bytes. The maker has the same graph, so the slot
   in the maker is the same slot. */
static int link_is(const Blob *b, size_t at, size_t slot, const Session *maker)
{
    unsigned char run[32], digest[32];
    return hex_bytes(maker->run, run) && hex_bytes(maker->session, digest)
        && word_at(b, at) == slot && !memcmp(b->p + at + 4, run, 32)
        && !memcmp(b->p + at + 36, digest, 32) && word_at(b, at + 68) == slot;
}

/* The options and the decisions of the S9 statement, see docs/AIR.md. A hit is
   1, one start is 2 and the repeat check is 3. No target with a proof has a
   candidate, so each found mask is 0. */
static const char *options_fault(const Blob *b, size_t at, const Step *s, size_t keys)
{
    size_t force = s->args & ARG_FORCE ? 1 : 0, repeat = s->args & ARG_DET ? 1 : 0;
    size_t ran = repeat ? 3 : 2, want, i;
    int ok = 1;
    if (word_at(b, at) != 0)
        return "the S9 statement has a wrong mode";
    if (word_at(b, at + 4) != force || word_at(b, at + 8) != repeat)
        return "the S9 statement has a wrong force or repeat word";
    for (i = 0; i < SLOTS; ++i) {
        want = i >= keys ? 0 : slot_hit(s->links, i) ? 1 : ran;
        ok = ok && word_at(b, at + 12 + 8*i) == want && word_at(b, at + 16 + 8*i) == 0;
    }
    return ok ? NULL : "the S9 statement has a wrong decision or found mask";
}

/* Fields 1 to 9 of a session statement. It has a link to the maker for each hit
   of the step. The test looks only at the magic and the options of the S9
   statement. */
static const char *statement_fault(const Blob *b, const Step *s, const Session *now,
                                   const Track *t)
{
    unsigned char run[32];
    const char *why;
    size_t n, links = hits_before(s->links, t->keys), at, i;
    int ok = 1;
    if (b->n < 88 || memcmp(b->p, "KILNSES1\1\0\0", 12))
        return "the statement has a wrong magic or version";
    if (!hex_bytes(now->run, run) || memcmp(b->p + 12, run, 32))
        return "the statement has a different run identifier";
    n = word_at(b, 44);
    if (n < 8 + S9_TAIL || n > S9_CAP || b->n != 88 + n + 32*t->keys + 72*links)
        return "the statement has a wrong length";
    if (memcmp(b->p + 48, "KILNAIR1", 8))
        return "the statement has no S9 statement";
    why = options_fault(b, 48 + n - S9_TAIL, s, t->keys);
    if (why)
        return why;
    at = 52 + n + 32*t->keys;
    if (word_at(b, 48 + n) != t->keys || word_at(b, at) != links)
        return "the statement has a wrong number of actions or links";
    for (i = 0; i < t->keys; ++i) {
        ok = ok && (!slot_hit(s->links, i)
                    || link_is(b, at + 4 + 72*hits_before(s->links, i), i,
                               &t->seen[t->maker[i]]));
    }
    return ok ? NULL : "a link of the statement is not to the maker";
}

static const char *proof_fault(const Blob *b, const Session *now, size_t proof_bytes)
{
    unsigned char digest[32];
    if (b->n < 56 || b->n > PROOF_CAP || word_at(b, 44) != b->n - 48
        || (proof_bytes && b->n != proof_bytes))
        return "the proof file has a wrong length";
    if (memcmp(b->p, "KILNPRF1\1\0\0", 12) || memcmp(b->p + 48, "KILNSTK2", 8))
        return "the proof file has a wrong magic or version";
    if (!hex_bytes(now->session, digest) || memcmp(b->p + 12, digest, 32))
        return "the proof file has a different session digest";
    return NULL;
}

/* The two files of the session that the line shows. */
static const char *pair_fault(const Track *t, const Step *step, Session *now)
{
    const char *why = NULL;
    Blob s = {NULL, 0}, p = {NULL, 0};
    char hash[65];
    if (!made_read(t->work, now->run, "statement", &s)
        || !made_read(t->work, now->run, "proof", &p))
        why = "the statement or the proof file is not there";
    if (!why) {
        hash_text(hash, &s);
        hash_text(now->proof, &p);
        why = strcmp(hash, now->session) ? "the session digest is not that of the statement"
                                         : statement_fault(&s, step, now, t);
    }
    if (!why)
        why = proof_fault(&p, now, t->proof_bytes);
    blob_free(&s);
    blob_free(&p);
    return why;
}

static const char *accepted_fault(const Outcome *r, const Session *now, const char *record,
                                  size_t links)
{
    char want[320];
    int n = snprintf(want, sizeof(want),
                     "{\"schema\":\"kiln-verify-v1\",\"result\":\"Accepted\",\"run\":\"%s\","
                     "\"session\":\"%s\",\"record\":\"%s\",\"links\":%u}\n",
                     now->run, now->session, record, (unsigned)links);
    if (r->late || r->signal || r->code)
        return "langc verify has a wrong exit";
    if (r->err.n)
        return "the error output of langc verify is not empty";
    return r->out.n == (size_t)n && !memcmp(r->out.p, want, r->out.n)
         ? NULL : "langc verify did not give the Accepted line";
}

static const char *replay_fault(const Outcome *r)
{
    Blob want = {NULL, 0};
    int ok = refusal_line(&want, "SESSION_REPLAY", NULL) && blob_same(&r->out, &want);
    blob_free(&want);
    if (r->late || r->signal || r->code != 1)
        return "the second langc verify with --record has a wrong exit";
    if (r->err.n)
        return "the error output of the second langc verify with --record is not empty";
    return ok ? NULL : "the second langc verify with --record did not give SESSION_REPLAY";
}

/* The runs of langc verify for one session. */
typedef enum {
    VERIFY_PLAIN, /* no --record */
    VERIFY_FIRST, /* --record, the first use of the identifier */
    VERIFY_AGAIN  /* the same command again */
} VerifyRun;

/* langc [--record RECORDS_DIR] verify RUN.proof RUN.statement. */
static int verify_run(const char *work, const Session *now, int record, Outcome *r)
{
    char dir[S12_PATH], records[S12_PATH], proof[S12_PATH], statement[S12_PATH], name[80];
    char *plain[] = {langc, "verify", proof, statement, NULL};
    char *argv[] = {langc, "--record", records, "verify", proof, statement, NULL};
    memset(r, 0, sizeof(*r));
    snprintf(name, sizeof(name), "%s.proof", now->run);
    if (!path_join(records, sizeof(records), work, RECORDS_DIR)
        || !path_join(dir, sizeof(dir), work, SESSIONS_DIR)
        || !path_join(proof, sizeof(proof), dir, name))
        return 0;
    snprintf(name, sizeof(name), "%s.statement", now->run);
    return path_join(statement, sizeof(statement), dir, name)
        && command_run(root_fd, record ? argv : plain, NULL, "verify", PROOF_MS, r);
}

static const char *verify_run_fault(const char *work, const Session *now, VerifyRun kind,
                                    size_t links)
{
    const char *why = "langc verify did not run";
    Outcome r;
    if (verify_run(work, now, kind != VERIFY_PLAIN, &r))
        why = kind == VERIFY_AGAIN ? replay_fault(&r)
            : accepted_fault(&r, now, kind == VERIFY_FIRST ? "FirstUse" : "Unchecked", links);
    if (why)
        outcome_print("verify", &r, SHOWN);
    outcome_free(&r);
    return why;
}

/* One record for each session with a proof, and no other name. */
static const char *records_fault(const Track *t, const Session *now)
{
    char dir[S12_PATH], path[S12_PATH];
    unsigned i;
    int names = 1, ok = path_join(dir, sizeof(dir), t->work, RECORDS_DIR)
                     && path_join(path, sizeof(path), dir, now->run) && !path_absent(path);
    for (i = 0; ok && i < t->count; ++i) {
        if (t->seen[i].session[0]) {
            ok = path_join(path, sizeof(path), dir, t->seen[i].run) && !path_absent(path);
            ++names;
        }
    }
    return ok && folder_count(dir) == names
         ? NULL : "the records directory does not have one name for each proof";
}

/* Without --record a statement with a link is refused. With it the record of the
   maker must be there. The verify run of an earlier step made that record. */
static const char *verify_fault(const Track *t, const Session *now, size_t links)
{
    const char *why = links ? NULL : verify_run_fault(t->work, now, VERIFY_PLAIN, links);
    if (!why)
        why = verify_run_fault(t->work, now, VERIFY_FIRST, links);
    if (!why)
        why = verify_run_fault(t->work, now, VERIFY_AGAIN, links);
    return why ? why : records_fault(t, now);
}

static int pair_stays(const char *work, const Session *old)
{
    Blob s = {NULL, 0}, p = {NULL, 0};
    char first[65], second[65];
    int ok = made_read(work, old->run, "statement", &s) && made_read(work, old->run, "proof", &p);
    if (ok) {
        hash_text(first, &s);
        hash_text(second, &p);
        ok = !strcmp(first, old->session) && !strcmp(second, old->proof);
    }
    blob_free(&s);
    blob_free(&p);
    return ok;
}

/* Two files for each session with a proof, and no other file. */
static const char *sessions_fault(const Track *t)
{
    char path[S12_PATH];
    unsigned i;
    int files = 0, ok = 1;
    for (i = 0; i < t->count; ++i) {
        if (t->seen[i].session[0]) {
            ok = ok && pair_stays(t->work, &t->seen[i]);
            files += 2;
        }
    }
    if (!ok)
        return "a file of a session is gone or changed";
    ok = path_join(path, sizeof(path), t->work, SESSIONS_DIR) && folder_count(path) == files;
    return ok ? NULL : "there is one more file in the sessions directory";
}

/* The index of the entry with this maker and this slot in it, or ENTRY_MAX. Two
   sessions can each have an entry with the same slot. */
static unsigned link_slot(const Entries *e, size_t slot, const Session *maker)
{
    unsigned char run[32];
    unsigned i = hex_bytes(maker->run, run) ? 0 : e->count;
    while (i < e->count && (e->bytes[i].n != LINK_SIZE || word_at(&e->bytes[i], 136) != slot
                            || memcmp(e->bytes[i].p + 72, run, 32)))
        ++i;
    return i < e->count ? i : ENTRY_MAX;
}

/* A good entry of this session. No message shows bytes of an entry. */
static const char *link_fault(const Entries *e, unsigned i, const Session *now)
{
    unsigned char key[32], run[32], digest[32];
    const Blob *b = &e->bytes[i];
    if (b->n != LINK_SIZE || e->mode[i] != 0600)
        return "a link entry has a wrong length or mode";
    if (!hex_bytes(e->name[i], key) || memcmp(b->p, "KILNLNK1", 8) || memcmp(b->p + 8, key, 32))
        return "a link entry has a wrong name, magic or key";
    if (!hex_bytes(now->run, run) || !hex_bytes(now->session, digest)
        || memcmp(b->p + 72, run, 32) || memcmp(b->p + 104, digest, 32))
        return "a link entry has a different maker";
    return sealed(b) ? NULL : "a link entry has a wrong last field";
}

/* The index of the entry with this name, or ENTRY_MAX. */
static unsigned link_name(const Entries *e, const char *name)
{
    unsigned i = 0;
    while (i < e->count && strcmp(e->name[i], name))
        ++i;
    return i < e->count ? i : ENTRY_MAX;
}

/* The old entry i is there with the same name, bytes and mode. */
static int link_stays(const Entries *found, const Entries *before, unsigned i)
{
    unsigned k = link_name(found, before->name[i]);
    return k < ENTRY_MAX && found->mode[k] == before->mode[i]
        && blob_same(&found->bytes[k], &before->bytes[i]);
}

/* One entry of this session for each action, with the names from before. */
static const char *entries_fault(const Entries *found, const Entries *before, const Session *now,
                                 size_t keys)
{
    const char *why = found->count == keys ? NULL : "not one link entry for each action";
    unsigned i;
    for (i = 0; !why && i < found->count; ++i)
        why = link_fault(found, i, now);
    for (i = 0; !why && i < keys; ++i)
        why = link_slot(found, i, now) < ENTRY_MAX ? NULL
                                                   : "no link entry has the slot of an action";
    for (i = 0; !why && i < before->count; ++i)
        why = link_name(found, before->name[i]) < ENTRY_MAX ? NULL
                                                            : "a link entry has a new name";
    return why;
}

/* Each old entry, and one new entry of this session for each action that ran. */
static const char *entries_mixed_fault(const Entries *found, const Entries *before,
                                       const Session *now, Links links, size_t keys)
{
    const size_t ran = keys - hits_before(links, keys);
    const char *why = NULL;
    unsigned i;
    if (found->count != before->count + ran)
        why = "not one new link entry for each action that ran";
    for (i = 0; !why && i < before->count; ++i)
        why = link_stays(found, before, i) ? NULL : "an old link entry is gone or changed";
    for (i = 0; !why && i < found->count; ++i)
        why = link_name(before, found->name[i]) < ENTRY_MAX ? NULL : link_fault(found, i, now);
    for (i = 0; !why && i < keys; ++i) {
        if (!slot_hit(links, i) && link_slot(found, i, now) == ENTRY_MAX)
            why = "no new link entry has the slot of an action that ran";
    }
    return why;
}

static const char *links_new_fault(Track *t, const Session *now, Links links)
{
    const char *why = "the link entries cannot be read";
    Entries found;
    if (entries_read(t->work, LINKS_DIR, &found))
        why = links == LINKS_NEW ? entries_fault(&found, &t->links, now, t->keys)
                                 : entries_mixed_fault(&found, &t->links, now, links, t->keys);
    else
        fault[0] = 0;
    if (why) {
        entries_free(&found);
        return why;
    }
    entries_free(&t->links);
    memcpy(&t->links, &found, sizeof(found));
    return NULL;
}

/* The names, the bytes and the modes are those from before the step. */
static const char *links_same_fault(const Track *t)
{
    static char why[256];
    char path[S12_PATH];
    DirFile want[ENTRY_MAX];
    unsigned i;
    if (!path_join(path, sizeof(path), t->work, LINKS_DIR))
        return "the path of the links is too long";
    if (!t->links.count)
        return folder_empty(path) ? NULL : "there is a link entry";
    for (i = 0; i < t->links.count; ++i) {
        want[i].name = t->links.name[i];
        want[i].bytes = &t->links.bytes[i];
        want[i].mode = t->links.mode[i];
    }
    if (dir_same(path, want, t->links.count, why, sizeof(why)))
        return NULL;
    fault[0] = 0;
    return why;
}

/* T = H(K12T, l, B), see SESSION.md. The entry has B at byte 40 and l at byte 140. */
static int tag_is(const unsigned char *tag, const Blob *entry)
{
    unsigned char text[68], want[32];
    memcpy(text, "K12T", 4);
    memcpy(text + 4, entry->p + 140, 32);
    memcpy(text + 36, entry->p + 40, 32);
    digest_of(text, sizeof(text), want);
    return !memcmp(tag, want, 32);
}

/* The index of the entry of action i of this statement, or ENTRY_MAX. On a hit
   the slot in the maker can differ from i. The link of the action has the same
   68 bytes as the entry: the maker, its session digest and the slot there. */
static unsigned tag_entry(const Blob *b, const Entries *e, size_t i, const Session *now,
                          Links links, size_t keys)
{
    const size_t link = 56 + word_at(b, 44) + 32*keys + 72*hits_before(links, i);
    unsigned k = 0;
    if (!slot_hit(links, i))
        return link_slot(e, i, now);
    while (k < e->count && (e->bytes[k].n != LINK_SIZE
                            || memcmp(e->bytes[k].p + 72, b->p + link + 4, 68)))
        ++k;
    return k < e->count ? k : ENTRY_MAX;
}

static const char *tags_fault(const Blob *b, const Entries *e, const Session *now, Links links,
                              size_t keys)
{
    const size_t tags = 52 + word_at(b, 44);
    size_t i;
    unsigned k;
    int ok = 1;
    for (i = 0; ok && i < keys; ++i) {
        k = tag_entry(b, e, i, now, links, keys);
        ok = k < ENTRY_MAX && tag_is(b->p + tags + 32*i, &e->bytes[k]);
    }
    return ok ? NULL : "the link tag of an action is not that of its link entry";
}

/* The starts of each action in the build reply, see RUN.md. The total is the
   sum. */
static const char *reply_starts_fault(const Blob *reply, const unsigned *starts, size_t keys)
{
    char want[80];
    unsigned i, total = 0;
    int ok = (size_t)text_count(reply, "\"starts\":") == keys + 1;
    for (i = 0; i < keys; ++i) {
        snprintf(want, sizeof(want), "{\"slot\":%u,\"status\":\"Ok\",\"starts\":%u,\"decision\":",
                 i, starts[i]);
        ok = ok && text_count(reply, want) == 1;
        total += starts[i];
    }
    if (!ok)
        return "the build reply has a wrong number of starts of an action";
    snprintf(want, sizeof(want), "],\"status\":\"Ok\",\"starts\":%u,\"executed\":", total);
    return text_count(reply, want) == 1 ? NULL : "the build reply has a wrong total of starts";
}

/* The decisions of the S9 statement give the starts. A hit (decision 1) has no
   start, decision 2 has one and decision 3 has two. */
static const char *starts_fault(const Blob *b, const Blob *reply, size_t keys)
{
    const size_t at = 48 + word_at(b, 44) - S9_TAIL + 12;
    unsigned i, starts[SLOTS];
    for (i = 0; i < SLOTS; ++i)
        starts[i] = i < keys ?(unsigned)word_at(b, at + 8*i) - 1 : 0;
    return reply_starts_fault(reply, starts, keys);
}

static const char *links_fault(const Step *s, Track *t, const Session *now)
{
    switch (s->links) {
    case LINKS_SAME:
    case LINKS_USED:
        return links_same_fault(t);
    case LINKS_NEW:
    case LINKS_MIXED:
    case LINKS_CUT:
    case LINKS_ADDED:
        return links_new_fault(t, now, s->links);
    }
    return "unknown links";
}

/* The rules of a step with a proof that also need the reply or the link entries.
   The starts come first, because that rule needs no link entry. */
static const char *rules_fault(const Step *s, Track *t, const Session *now, const Blob *reply)
{
    Blob b = {NULL, 0};
    const char *why = NULL;
    if (!made_read(t->work, now->run, "statement", &b))
        why = "the statement file is gone";
    if (!why)
        why = starts_fault(&b, reply, t->keys);
    if (!why)
        why = links_fault(s, t, now);
    if (!why && s->links != LINKS_SAME)
        why = tags_fault(&b, &t->links, now, s->links, t->keys);
    blob_free(&b);
    return why;
}

static int run_is_new(const Track *t, const Session *now)
{
    unsigned i;
    int ok = 1;
    for (i = 0; i < t->count; ++i)
        ok = ok && strcmp(t->seen[i].run, now->run);
    return ok;
}

/* The session of this step is the maker of the link entry of each slot that ran.
   Its index in `seen` is t->count. A step with no proof has LINKS_SAME, and then
   no maker changes. */
static void makers_set(Track *t, Links links)
{
    size_t i;
    for (i = 0; links != LINKS_SAME && i < t->keys; ++i) {
        if (!slot_hit(links, i))
            t->maker[i] = t->count;
    }
}

/* The files after a step with a good session line. A hit makes no new entry, so
   its link is to the session that made the entry in an earlier step. */
static const char *files_fault(const Step *s, Track *t, Session *now, const Blob *out)
{
    const char *why = run_is_new(t, now) ? NULL : "the run identifier is not new";
    if (!why && now->session[0])
        why = pair_fault(t, s, now);
    if (!why && now->session[0])
        why = verify_fault(t, now, hits_before(s->links, t->keys));
    if (!why)
        why = now->session[0] ? rules_fault(s, t, now, out) : links_fault(s, t, now);
    if (why)
        return why;
    makers_set(t, s->links);
    memcpy(&t->seen[t->count++], now, sizeof(*now));
    return sessions_fault(t);
}

/* The rest of the line after the run identifier. */

static const char *proof_line_fault(const char *at, Session *now)
{
    int ok = text_take(&at, "\",\"result\":\"Proof\",\"session\":\"") && hex_take(&at, now->session)
          && !strcmp(at, "\"}\n");
    return ok ? NULL : "the session line is not that of a proof";
}

/* RunFailed has the build status as its detail. No other reason in the rows
   has a detail. */
static const char *no_proof_line_fault(const char *at, const char *reason, const Blob *build)
{
    char status[80], detail[96] = "null", want[256];
    if (!strcmp(reason, "RunFailed")) {
        if (!status_of(build, status, sizeof(status)))
            return "the build output of the twin has no status";
        snprintf(detail, sizeof(detail), "\"%s\"", status);
    }
    snprintf(want, sizeof(want), "\",\"result\":\"NoProof\",\"reason\":\"%s\",\"detail\":%s}\n",
             reason, detail);
    return strcmp(at, want) ? "the session line has a different result, reason or detail" : NULL;
}

/* Exactly one line, equal to that of SESSION.md in each byte. */
static const char *line_fault(const unsigned char *p, size_t n, const Step *s, const Blob *build,
                              Session *now)
{
    char line[1024];
    const char *at = line;
    if (!n || p[n - 1] != '\n' || memchr(p, '\n', n) != p + n - 1)
        return "not one session line after the build output";
    if (n >= sizeof(line))
        return "the session line is too long";
    memcpy(line, p, n);
    line[n] = 0;
    if (!text_take(&at, "{\"schema\":\"kiln-session-v1\",\"run\":\"") || !hex_take(&at, now->run))
        return "the session line has a wrong schema or run identifier";
    return strcmp(s->reason, "Proof") ? no_proof_line_fault(at, s->reason, build)
                                      : proof_line_fault(at, now);
}

static const char *output_fault(const Step *s, const Outcome *twin, const Outcome *r, Session *now)
{
    size_t n = twin->out.n;
    if (r->out.n < n || (n && memcmp(r->out.p, twin->out.p, n)))
        return "the build output is not that of the twin";
    if (!s->reason)
        return r->out.n == n ? NULL : "more output than the twin";
    return line_fault(r->out.p + n, r->out.n - n, s, &twin->out, now);
}

/* The number of session lines in the complete output. */
static int lines_count(const Blob *out)
{
    return text_count(out, "\"kiln-session-v1\"");
}

static const char *step_fault(const Step *s, const Outcome *twin, const Outcome *r, Session *now)
{
    if (r->late || r->signal)
        return "the command did not end by itself";
    if (r->code != (s->code == AS_TWIN ? twin->code : s->code))
        return "wrong exit";
    if (s->reason && r->err.n)
        return "the error output is not empty";
    if (!s->reason && !blob_same(&r->err, &twin->err))
        return "the error output is not that of the twin";
    if (lines_count(&r->out) != (s->reason ? 1 : 0))
        return "the output has a wrong number of session lines";
    return output_fault(s, twin, r, now);
}

static const char *after_fault(const char *work, const Row *row, const Entries *before)
{
    char path[S12_PATH];
    int ok = 0;
    switch (row->after) {
    case AFTER_ANY:
        return NULL;
    case AFTER_STAY:
        ok = entries_stay(work, before);
        return ok ? NULL : "an action entry is gone or changed";
    case AFTER_NO_LINKS:
        ok = path_join(path, sizeof(path), work, "output/.kiln/links") && path_absent(path);
        return ok ? NULL : "there is a links directory";
    case AFTER_NO_SESSION:
        ok = path_join(path, sizeof(path), work, "output/.kiln/sessions") && folder_empty(path);
        return ok ? NULL : "there is a session file";
    case AFTER_NO_ENTRY:
        ok = path_join(path, sizeof(path), work, ACTIONS_DIR) && folder_empty(path);
        return ok ? NULL : "there is a file in the actions directory";
    }
    return "unknown check";
}

/* The rules of the twin: the number of its actions, their starts and the word of
   the row. LINKS_SAME says nothing about the starts, so they are not tested. */
static const char *twin_fault(const Row *row, const Step *s, const Outcome *twin)
{
    const unsigned each = s->args & ARG_DET ? 2 : 1;
    const char *why = NULL;
    unsigned i, starts[SLOTS];
    for (i = 0; i < SLOTS; ++i)
        starts[i] = slot_hit(s->links, i) ? 0 : each;
    if (row->keys && (unsigned)text_count(&twin->out, "{\"slot\":") != row->keys)
        why = "the twin has a wrong number of actions";
    if (!why && s->links != LINKS_SAME)
        why = reply_starts_fault(&twin->out, starts, row->keys ? row->keys : ACTIONS);
    if (!why && row->word && !text_count(&twin->out, row->word)
        && !text_count(&twin->err, row->word))
        why = "the output of the twin does not have the word of the row";
    return why;
}

/* The change after a step, see ChangeKind. */

static int bytes_change(Track *t, unsigned i, const char *dir, const char *edit)
{
    Symbol list[2];
    Symbols known;
    Blob *b = &t->links.bytes[i];
    Blob out = {NULL, 0};
    int ok;
    list[0].name = "KEY";
    list[1].name = "B";
    known.list = list;
    known.count = COUNT(list);
    memcpy(list[1].bytes, b->p + 40, 32);
    ok = hex_bytes(t->links.name[i], list[0].bytes) && edit_apply(b, edit, &known, &out)
      && file_put(dir, t->links.name[i], &out, 0600);
    if (!ok) {
        blob_free(&out);
        return setup_fault("cannot change the link entry", edit);
    }
    blob_free(b);
    b->p = out.p;
    b->n = out.n;
    return 1;
}

static int mode_change(Track *t, unsigned i, const char *dir, unsigned mode)
{
    char path[S12_PATH];
    if (!path_join(path, sizeof(path), dir, t->links.name[i]))
        return 0;
    if (chmod(path, (mode_t)mode))
        return setup_fault("cannot change the mode", path);
    t->links.mode[i] = mode;
    return 1;
}

/* Version 1 of source 2 with a comment. The tool drops the text from # to the end
   of the line, so the object is that of version 1. */
static int comment_change(const char *work)
{
    return source_write(work, 2, "int s2 = 1;# 2\n");
}

/* Each source gets a time from one hour before. */
static int times_change(const char *work)
{
    char name[64], path[S12_PATH];
    struct timespec at[2];
    struct stat was, now;
    unsigned i;
    int ok = 1;
    memset(at, 0, sizeof(at));
    for (i = 1; ok && i <= SOURCES; ++i) {
        snprintf(name, sizeof(name), "source/src/%u.c", i);
        ok = path_join(path, sizeof(path), work, name)
          && (!stat(path, &was) || setup_fault("cannot read the time", path));
        at[0].tv_sec = at[1].tv_sec = ok ? was.st_mtime - 3600 : 0;
        ok = ok && ((!utimensat(AT_FDCWD, path, at, 0) && !stat(path, &now))
                    || setup_fault("cannot change the time", path))
          && (now.st_mtime != was.st_mtime || setup_fault("the time did not change", path));
    }
    return ok;
}

static int tool_change(const char *work)
{
    return file_put(work, "bin/tools/cc", &tool2, 0700);
}

static int change_apply(const Row *row, unsigned step, Track *t, const char *other)
{
    const Change *c = &row->change[step];
    unsigned i = link_slot(&t->links, 0, &t->seen[0]);
    char dir[S12_PATH];
    if (c->kind == CHANGE_NONE)
        return 1;
    if (c->kind == CHANGE_SOURCE)
        return source_put(t->work, 2, 2) && source_put(other, 2, 2);
    if (c->kind == CHANGE_COMMENT)
        return comment_change(t->work) && comment_change(other);
    if (c->kind == CHANGE_TIMES)
        return times_change(t->work) && times_change(other);
    if (c->kind == CHANGE_TOOL)
        return tool_change(t->work) && tool_change(other);
    if (i == ENTRY_MAX || !path_join(dir, sizeof(dir), t->work, LINKS_DIR))
        return setup_fault("no link entry with slot 0", row->name);
    return c->kind == CHANGE_BYTES ? bytes_change(t, i, dir, c->edit)
                                   : mode_change(t, i, dir, c->mode);
}

/* The rows. */

static int twin_good(const Step *s, const Outcome *twin)
{
    int ok = !twin->late && !twin->signal
          && (s->twin == AS_TWIN ? twin->code > 0 && twin->code != 2 : twin->code == s->twin);
    if (!ok)
        outcome_print("twin", twin, SHOWN);
    return ok || setup_fault("the twin has a wrong exit", "step");
}

static void step_print(const Row *row, unsigned i, const char *why, const Outcome *twin,
                       const Outcome *r)
{
    const Step *s = &row->step[i];
    printf("FAIL %s step %u: %s, want exit %d, got exit %d\n", row->name, i + 1, why,
           s->code == AS_TWIN ? twin->code : s->code, r->code);
    head_print("out", &r->out, SHOWN);
    head_print("err", &r->err, SHOWN);
    if (s->code == AS_TWIN || twin->err.n)
        outcome_print("twin", twin, SHOWN);
}

/* The twin runs before the real command, so a wrong row or fixture starts no
   prover. */
static int twin_run(const Row *row, unsigned i, const char *other, const Command *c, Outcome *twin)
{
    const Step *s = &row->step[i];
    const char *why = NULL;
    int ok = build_run(other, c, twin) && twin_good(s, twin);
    if (ok)
        why = twin_fault(row, s, twin);
    if (why) {
        printf("FAIL %s step %u: %s\n", row->name, i + 1, why);
        outcome_print("twin", twin, SHOWN_CONTROL);
    }
    return ok && !why;
}

/* 1: good. 0: a failure or a setup fault. The caller looks at `fault`. With
   `twins` the real command does not run. */
static int step_run(const Row *row, unsigned i, Track *t, const char *other, int twins)
{
    const Step *s = &row->step[i];
    const char *why = NULL;
    Command c;
    Outcome r, twin;
    Session now;
    int ok, real;
    memset(&now, 0, sizeof(now));
    memset(&r, 0, sizeof(r));
    memset(&twin, 0, sizeof(twin));
    c.file = s->file ? s->file : row->file;
    c.target = row->target;
    c.mark = row->mark;
    c.stop_output = 0;
    c.lost = row->lost;
    c.limit_ms = s->limit_ms;
    c.args = s->args & ~ARG_SESSION;
    ok = twin_run(row, i, other, &c, &twin);
    c.args = s->args;
    c.stop_output = row->stop_output;
    real = ok && !twins && build_run(t->work, &c, &r);
    if (real)
        why = step_fault(s, &twin, &r, &now);
    if (real && !why && s->reason)
        why = files_fault(s, t, &now, &r.out);
    if (why)
        step_print(row, i, why, &twin, &r);
    outcome_free(&r);
    outcome_free(&twin);
    return ok && (twins || real) && !why;
}

static int after_run(const Row *row, const char *work, const Entries *before)
{
    const char *why = after_fault(work, row, before);
    if (why)
        printf("FAIL %s after the last step: %s\n", row->name, why);
    return !why;
}

/* With `twins` there is no session and no check of the work directory. */
static int row_run(const Row *row, int twins)
{
    char work[S12_PATH], other[S12_PATH], name[64];
    Entries before;
    Track t;
    unsigned i;
    int ok;
    memset(&t, 0, sizeof(t));
    t.work = work;
    t.keys = row->keys ? row->keys : ACTIONS;
    t.proof_bytes = row->proof_bytes;
    before.count = 0;
    fault[0] = 0;
    snprintf(name, sizeof(name), "%s.case", row->name);
    ok = work_make(work, name) && folder(work, RECORDS_DIR, 0700);
    snprintf(name, sizeof(name), "%s.twin", row->name);
    ok = ok && work_make(other, name) && prepare(work, row) && prepare(other, row)
      && entries_read(work, ACTIONS_DIR, &before);
    for (i = 0; ok && i < STEPS; ++i) {
        ok = !row->step[i].limit_ms || step_run(row, i, &t, other, twins);
        ok = ok && (i == STEPS - 1 || change_apply(row, i, &t, other));
    }
    ok = ok && (twins || after_run(row, work, &before));
    entries_free(&before);
    entries_free(&t.links);
    if (fault[0])
        printf("SETUP %s: %s\n", row->name, fault);
    return ok && !fault[0];
}

/* The usage errors. */

/* Run the command in a new empty tree. The control has no --session. */
static int usage_run(const Usage *u, int control, char *work, Outcome *r)
{
    char file[S12_PATH], name[64], *argv[10];
    unsigned i;
    int n = 0;
    snprintf(name, sizeof(name), "%s.%s", u->name, control ? "control" : "case");
    if (!path_join(work, S12_PATH, root, name) || !path_join(file, sizeof(file), root, GRAPH)
        || !folder(root, name, 0700))
        return 0;
    argv[n++] = langc;
    argv[n++] = "--root";
    argv[n++] = work;
    for (i = 0; i < USAGE_WORDS && u->word[i]; ++i) {
        if (!control || strcmp(u->word[i], "--session"))
            argv[n++] = (char *)u->word[i];
    }
    argv[n++] = file;
    argv[n++] = "two";
    argv[n++] = (char *)u->loc;
    argv[n] = NULL;
    return command_run(root_fd, argv, NULL, "run", FAST_MS, r);
}

/* The control shows that --session is the only cause of the usage error. */
static const char *usage_fault(const char *work, const Outcome *r, const Outcome *control)
{
    if (r->late || r->signal || r->code != 2)
        return "the exit is not 2";
    if (r->out.n)
        return "the output is not empty";
    if (!folder_empty(work))
        return "the command made a file or a directory";
    if (control->late || control->signal || control->code == 2)
        return "the command without --session has a wrong exit";
    return NULL;
}

static int usage_check(const Usage *u)
{
    char work[S12_PATH], other[S12_PATH];
    const char *why = NULL;
    Outcome r, control;
    int ok;
    fault[0] = 0;
    memset(&r, 0, sizeof(r));
    memset(&control, 0, sizeof(control));
    ok = usage_run(u, 1, other, &control) && usage_run(u, 0, work, &r);
    if (ok)
        why = usage_fault(work, &r, &control);
    if (why) {
        printf("FAIL %s: %s\n", u->name, why);
        outcome_print("case", &r, SHOWN);
        outcome_print("control", &control, SHOWN);
    }
    if (fault[0])
        printf("SETUP %s: %s\n", u->name, fault);
    outcome_free(&r);
    outcome_free(&control);
    return ok && !why;
}

/* The same small build without --session. */
static int control_run(void)
{
    char work[S12_PATH];
    memset(work, 0, sizeof(work));
    return work_make(work, "control") && plain_build(work, GRAPH, "two", SHOWN_CONTROL);
}

/* The controls of the rules that only a row with a proof can show. The test
   makes the bytes: a statement with the smallest S9 statement, the link entries
   and the build reply. K1 to K6 are for a row that gives its number of actions
   or the length of its proof files. K5, K7 and K8 are also for a row with no
   proof: K5 for the rules of the twin, K7 for the actions directory and K8 for
   the changes after a step. */

enum { RULE_S9 = 8 + S9_TAIL, RULE_DECISIONS = 48 + 8 + 12, RULE_TAGS = 52 + RULE_S9 };
/* RULE_LINKS is for ACTIONS actions, RULE_SIZE is for SLOTS actions and links. */
enum { RULE_LINKS = RULE_TAGS + 32*ACTIONS + 4, RULE_SIZE = RULE_TAGS + 104*SLOTS + 36 };
/* The number of actions of the controls K1 to K4. K1, K2 and K4 also have cases
   with SLOTS actions. */
enum { RULE_KEYS = 4 };

static unsigned char rule_statement[RULE_SIZE], rule_bytes[SLOTS + 1][LINK_SIZE];
/* The maker of each hit, and the session of the statement. */
static Session rule_maker, rule_now;

static void rule_session(Session *s, char run, char session)
{
    memset(s->run, run, 64);
    memset(s->session, session, 64);
}

/* The entry of action i. The mixed case has an old entry before it. */
static unsigned rule_index(Links links, unsigned i, unsigned keys)
{
    return links == LINKS_MIXED ? i + 1 : keys - 1 - i;
}

static void rule_entry(Entries *e, unsigned k, const Session *maker, unsigned slot,
                       unsigned action)
{
    unsigned char *p = rule_bytes[k];
    memset(e->name[k], '0' + k, 64);
    e->name[k][64] = 0;
    e->bytes[k].p = p;
    e->bytes[k].n = LINK_SIZE;
    e->mode[k] = 0600;
    memcpy(p, "KILNLNK1", 8);
    hex_bytes(e->name[k], p + 8);
    memset(p + 40, 'A' + action, 32);
    hex_bytes(maker->run, p + 72);
    hex_bytes(maker->session, p + 104);
    p[136] = (unsigned char)slot;
    memset(p + 140, 'a' + action, 32);
    digest_of(p, LINK_SIZE - 32, p + LINK_SIZE - 32);
}

/* If each action is a hit, its slot in the maker is the index k and not i. The
   old entry of the mixed case has the slot of the action that ran. */
static void rule_make(Blob *b, Entries *e, Links links, unsigned keys)
{
    const size_t hits = hits_before(links, keys), at = RULE_TAGS + 32*keys + 4;
    unsigned char text[68], *link = rule_statement + at;
    unsigned i, k;
    int hit;
    memset(rule_statement, 0, sizeof(rule_statement));
    memset(rule_bytes, 0, sizeof(rule_bytes));
    rule_session(&rule_maker, 'a', 'b');
    rule_session(&rule_now, 'c', 'd');
    memcpy(rule_statement, "KILNSES1\1\0\0", 12);
    hex_bytes(rule_now.run, rule_statement + 12);
    rule_statement[44] = RULE_S9;
    memcpy(rule_statement + 48, "KILNAIR1", 8);
    rule_statement[RULE_TAGS - 4] = (unsigned char)keys;
    rule_statement[at - 4] = (unsigned char)hits;
    memcpy(text, "K12T", 4);
    for (i = 0; i < keys; ++i) {
        hit = slot_hit(links, i);
        k = rule_index(links, i, keys);
        rule_statement[RULE_DECISIONS + 8*i] = hit ? 1 : 2;
        memset(text + 4, 'a' + i, 32);
        memset(text + 36, 'A' + i, 32);
        digest_of(text, sizeof(text), rule_statement + RULE_TAGS + 32*i);
        rule_entry(e, k, hit ? &rule_maker : &rule_now, links == LINKS_USED ? k : i, i);
        if (hit) {
            link[0] = (unsigned char)i;
            memcpy(link + 4, rule_bytes[k] + 72, 68);
            link += 72;
        }
    }
    if (links == LINKS_MIXED)
        rule_entry(e, 0, &rule_maker, 1, keys);
    e->count = links == LINKS_MIXED ? keys + 1 : keys;
    b->p = rule_statement;
    b->n = at + 72*hits + 32;
}

/* The rule of the statement wants the same slot in the maker, so each link gets
   it here. */
static void rule_slots(Links links, unsigned keys)
{
    unsigned char *link = rule_statement + RULE_TAGS + 32*keys + 4;
    unsigned j;
    for (j = 0; j < hits_before(links, keys); ++j)
        link[72*j + 68] = link[72*j];
}

/* A control needs the exact reason, so that no other rule hides the fault. */
static int reason_good(const char *control, unsigned i, const char *why, const char *want)
{
    int ok = why && want ? !strcmp(why, want) : why == want;
    if (!ok)
        printf("SETUP %s: case %u has the result: %s\n", control, i, why ? why : "no fault");
    return ok;
}

typedef struct {
    Links links;
    unsigned keys;
} TagsCase;

static const TagsCase tags_cases[] = {
    {LINKS_NEW, ACTIONS}, {LINKS_USED, ACTIONS}, {LINKS_MIXED, ACTIONS},
    {LINKS_NEW, RULE_KEYS}, {LINKS_USED, RULE_KEYS}, {LINKS_CUT, RULE_KEYS},
    {LINKS_NEW, 1}, {LINKS_USED, 1},
    {LINKS_NEW, SLOTS}, {LINKS_USED, SLOTS}, {LINKS_CUT, SLOTS}
};

static int tag_change_seen(unsigned char *byte, const Blob *b, const Entries *e,
                           const TagsCase *c)
{
    int seen;
    *byte ^= 1;
    seen = tags_fault(b, e, &rule_now, c->links, c->keys) != NULL;
    *byte ^= 1;
    return seen;
}

/* One byte changes for each action: in the tag, in B, in the maker, in the slot
   and in l. */
static int tags_case_good(unsigned n)
{
    static const unsigned char at[] = {71, 72, 136, 140};
    static Entries e;
    const TagsCase *c = tags_cases + n;
    Blob b;
    unsigned i, j;
    int ok, seen;
    rule_make(&b, &e, c->links, c->keys);
    ok = reason_good("K4 tags", n, tags_fault(&b, &e, &rule_now, c->links, c->keys), NULL);
    for (i = 0; i < c->keys; ++i) {
        seen = tag_change_seen(rule_statement + RULE_TAGS + 32*i + 31, &b, &e, c);
        for (j = 0; j < COUNT(at); ++j)
            seen = tag_change_seen(rule_bytes[rule_index(c->links, i, c->keys)] + at[j], &b, &e, c)
                && seen;
        if (!seen)
            printf("SETUP K4 tags: case %u does not see a change of action %u\n", n, i);
        ok = ok && seen;
    }
    return ok;
}

/* K4, the link tags with two, four, one and eight actions. */
static int tags_control(void)
{
    unsigned i;
    int ok = 1;
    for (i = 0; i < COUNT(tags_cases); ++i)
        ok = tags_case_good(i) && ok;
    return ok;
}

#define BAD_LENGTH "the statement has a wrong length"
#define BAD_DECISION "the S9 statement has a wrong decision or found mask"
#define BAD_NUMBER "the statement has a wrong number of actions or links"
#define BAD_LINK "a link of the statement is not to the maker"

typedef struct {
    Links made;         /* the bytes are those of this kind of step */
    Step step;          /* the step that the rule gets */
    unsigned at, size;  /* the bytes that change */
    unsigned char mask;
    const char *reason; /* NULL: no fault */
} StatementCase;

/* The mask 44 gives the run and the digest of a second session. */
static const StatementCase statement_cases[] = {
    {LINKS_NEW, FIRST, 0, 0, 0, NULL},
    {LINKS_USED, LINKED, 0, 0, 0, NULL},
    {LINKS_MIXED, MIXED, 0, 0, 0, NULL},
    {LINKS_USED, LINKED, RULE_LINKS + 4, 64, 0x44, BAD_LINK},
    {LINKS_USED, LINKED, RULE_LINKS + 76, 64, 0x44, BAD_LINK},
    {LINKS_MIXED, MIXED, RULE_LINKS + 4, 64, 0x44, BAD_LINK},
    {LINKS_MIXED, MIXED, RULE_LINKS, 1, 1, BAD_LINK},
    {LINKS_MIXED, MIXED, RULE_LINKS + 68, 1, 1, BAD_LINK},
    {LINKS_MIXED, MIXED, RULE_DECISIONS, 1, 3, BAD_DECISION},
    {LINKS_MIXED, MIXED, RULE_DECISIONS + 8, 1, 3, BAD_DECISION},
    {LINKS_MIXED, MIXED, RULE_LINKS - 4, 1, 3, BAD_NUMBER},
    {LINKS_NEW, MIXED, 0, 0, 0, BAD_LENGTH},
    {LINKS_USED, MIXED, 0, 0, 0, BAD_LENGTH},
    {LINKS_MIXED, FIRST, 0, 0, 0, BAD_LENGTH},
    {LINKS_MIXED, LINKED, 0, 0, 0, BAD_LENGTH}
};

static int statement_control(void)
{
    static Entries e;
    static Track t;
    const StatementCase *c;
    Blob b;
    unsigned i, j;
    int ok = 1;
    rule_session(&t.seen[0], 'a', 'b');
    t.keys = ACTIONS;
    for (i = 0; i < COUNT(statement_cases); ++i) {
        c = statement_cases + i;
        rule_make(&b, &e, c->made, ACTIONS);
        rule_slots(c->made, ACTIONS);
        for (j = 0; j < c->size; ++j)
            rule_statement[c->at + j] ^= c->mask;
        ok = reason_good("statement", i, statement_fault(&b, &c->step, &rule_now, &t), c->reason)
          && ok;
    }
    return ok;
}

/* The mask gives the run and the digest of the second session to a link of the
   first one. */
static void link_move(unsigned char *link)
{
    unsigned j;
    for (j = 0; j < 64; ++j)
        link[4 + j] ^= 0x44;
}

/* K1. Each action is a hit, and the second session made the entry of slot 1.
   Case 0 has each link to the first session. In case 1 each link is to its
   maker. In case 2 the link of slot 3 is to the second session too. Cases 3 to 7
   have SLOTS actions. In case 3 each link is to its maker. In each case after it
   the link of the slot with the number of the case is to the second session too. */
static int linked_control(void)
{
    static const Step step = LINKED;
    static Entries e;
    static Track t;
    unsigned char *link = rule_statement + RULE_TAGS + 32*RULE_KEYS + 4;
    Blob b;
    unsigned i;
    int ok;
    rule_session(&t.seen[0], 'a', 'b');
    rule_session(&t.seen[1], 'e', 'f');
    t.count = 2;
    t.keys = RULE_KEYS;
    t.maker[1] = 1;
    rule_make(&b, &e, LINKS_USED, RULE_KEYS);
    rule_slots(LINKS_USED, RULE_KEYS);
    ok = reason_good("K1 linked", 0, statement_fault(&b, &step, &rule_now, &t), BAD_LINK);
    link_move(link + 72);
    ok = reason_good("K1 linked", 1, statement_fault(&b, &step, &rule_now, &t), NULL) && ok;
    link_move(link + 72*3);
    ok = reason_good("K1 linked", 2, statement_fault(&b, &step, &rule_now, &t), BAD_LINK) && ok;
    link = rule_statement + RULE_TAGS + 32*SLOTS + 4;
    t.keys = SLOTS;
    rule_make(&b, &e, LINKS_USED, SLOTS);
    rule_slots(LINKS_USED, SLOTS);
    link_move(link + 72);
    ok = reason_good("K1 linked", 3, statement_fault(&b, &step, &rule_now, &t), NULL) && ok;
    for (i = 4; i < SLOTS; ++i) {
        link_move(link + 72*i);
        ok = reason_good("K1 linked", i, statement_fault(&b, &step, &rule_now, &t), BAD_LINK) && ok;
        link_move(link + 72*i);
    }
    return ok;
}

typedef struct {
    Links links;
    unsigned keys;
    unsigned maker[SLOTS]; /* the makers after this step */
} MakersCase;

/* The index of the session is that of the case. The step of case 4 has no proof.
   A step with four actions does not change the makers of the slots 4 to 7. */
static const MakersCase makers_cases[] = {
    {LINKS_NEW, RULE_KEYS, {0, 0, 0, 0, 9, 9, 9, 9}},
    {LINKS_CUT, RULE_KEYS, {0, 1, 0, 0, 9, 9, 9, 9}},
    {LINKS_USED, RULE_KEYS, {0, 1, 0, 0, 9, 9, 9, 9}},
    {LINKS_ADDED, RULE_KEYS, {3, 3, 3, 3, 9, 9, 9, 9}},
    {LINKS_SAME, RULE_KEYS, {3, 3, 3, 3, 9, 9, 9, 9}},
    {LINKS_NEW, SLOTS, {5, 5, 5, 5, 5, 5, 5, 5}},
    {LINKS_CUT, SLOTS, {5, 6, 5, 5, 5, 5, 5, 5}},
    {LINKS_ADDED, SLOTS, {7, 7, 7, 7, 7, 7, 7, 7}}
};

/* K2. Before the first step each maker has an index that no session has. */
static int makers_control(void)
{
    static Track t;
    unsigned i, j, *m = t.maker;
    int good, ok = 1;
    for (i = 0; i < SLOTS; ++i)
        m[i] = 9;
    for (i = 0; i < COUNT(makers_cases); ++i) {
        t.count = i;
        t.keys = makers_cases[i].keys;
        makers_set(&t, makers_cases[i].links);
        good = !memcmp(m, makers_cases[i].maker, sizeof(makers_cases[i].maker));
        if (!good) {
            printf("SETUP K2 makers: case %u has the makers ", i);
            for (j = 0; j < SLOTS; ++j)
                printf("%u", m[j]);
            putchar('\n');
        }
        ok = ok && good;
    }
    return ok;
}

#define BAD_OLD "an old link entry is gone or changed"

typedef struct {
    unsigned count;     /* the entries that are there. The new entry is the last one */
    unsigned entry;     /* the entry that changes. 0: not used. 1: the hit. 2: new */
    char digit;         /* its name has 64 times this digit */
    unsigned mode;
    unsigned at;        /* the byte that changes. The last field stays correct */
    unsigned char mask;
    const char *reason; /* NULL: no fault */
} EntriesCase;

static const EntriesCase entries_cases[] = {
    {3, 0, '0', 0600, 0, 0, NULL},
    {2, 0, '0', 0600, 0, 0, "not one new link entry for each action that ran"},
    {3, 0, '9', 0600, 0, 0, BAD_OLD},
    {3, 0, '0', 0600, 40, 1, BAD_OLD},
    {3, 1, '1', 0600, 40, 1, BAD_OLD},
    {3, 1, '1', 0400, 0, 0, BAD_OLD},
    {3, 2, '2', 0600, 72, 1, "a link entry has a different maker"},
    {3, 2, '2', 0600, 136, 1, "no new link entry has the slot of an action that ran"}
};

/* The mixed case. The entries from before are a copy of the first two. */
static int entries_control(void)
{
    static unsigned char old[ACTIONS][LINK_SIZE];
    static Entries found, before;
    const EntriesCase *c;
    unsigned char *p;
    Blob b;
    unsigned i, j;
    int ok = 1;
    for (i = 0; i < COUNT(entries_cases); ++i) {
        c = entries_cases + i;
        rule_make(&b, &found, LINKS_MIXED, ACTIONS);
        memcpy(old, rule_bytes, sizeof(old));
        memcpy(&before, &found, sizeof(before));
        before.count = ACTIONS;
        for (j = 0; j < ACTIONS; ++j)
            before.bytes[j].p = old[j];
        found.count = c->count;
        found.mode[c->entry] = c->mode;
        memset(found.name[c->entry], c->digit, 64);
        p = rule_bytes[c->entry];
        p[c->at] ^= c->mask;
        digest_of(p, LINK_SIZE - 32, p + LINK_SIZE - 32);
        ok = reason_good("entries", i, entries_mixed_fault(&found, &before, &rule_now, LINKS_MIXED,
                                                           ACTIONS), c->reason) && ok;
    }
    return ok;
}

typedef struct {
    Links links;
    char run;            /* the digit of the run. The digest has the next one */
    unsigned first, end; /* the new entries of the case */
    unsigned slot;       /* the slot of the first new entry */
    unsigned action;     /* it gives B and l of entry 1. 1: they do not change */
    const char *reason;  /* NULL: no fault */
} LinksCase;

/* The step with LINKS_NEW is cases 0 to 2, the step with LINKS_CUT is cases 3 and
   4, the step with LINKS_ADDED is cases 5 to 7. Each step has its own session. In
   cases 1 and 6 the last entry has slot 2, so the slots are 0, 1, 2 and 2. */
static const LinksCase links_cases[] = {
    {LINKS_NEW, 'a', 0, 4, 0, 1, NULL},
    {LINKS_NEW, 'a', 3, 4, 2, 1, "no link entry has the slot of an action"},
    {LINKS_NEW, 'a', 3, 4, 3, 1, NULL},
    {LINKS_CUT, 'c', 4, 5, 1, 9, BAD_OLD},
    {LINKS_CUT, 'c', 5, 5, 0, 1, NULL},
    {LINKS_ADDED, 'e', 5, 9, 0, 9, BAD_OLD},
    {LINKS_ADDED, 'e', 8, 9, 2, 1, "no new link entry has the slot of an action that ran"},
    {LINKS_ADDED, 'e', 8, 9, 3, 1, NULL}
};

static int entry_put(const char *dir, unsigned k, const Session *maker, unsigned slot,
                     unsigned action)
{
    static Entries e;
    rule_entry(&e, k, maker, slot, action);
    return file_put(dir, e.name[k], &e.bytes[k], 0600);
}

/* K3. The entries are on the disk, because links_fault reads them there. A good
   case leaves its entries in t.links for the next one. */
static int links_control(void)
{
    static Track t;
    static Session now;
    const LinksCase *c;
    Step step = FIRST;
    char work[S12_PATH], dir[S12_PATH];
    unsigned i, k;
    int ok = 1, ready = path_join(work, sizeof(work), root, "links.case")
                     && path_join(dir, sizeof(dir), work, LINKS_DIR)
                     && folder(root, "links.case", 0700) && folder(work, "output", 0700)
                     && folder(work, "output/.kiln", 0700) && folder(work, LINKS_DIR, 0700);
    rule_session(&t.seen[0], 'a', 'b');
    t.work = work;
    t.keys = RULE_KEYS;
    for (i = 0; ready && i < COUNT(links_cases); ++i) {
        c = links_cases + i;
        rule_session(&now, c->run, (char)(c->run + 1));
        for (k = c->first; ready && k < c->end; ++k)
            ready = entry_put(dir, k, &now, c->slot + k - c->first, k);
        ready = ready && entry_put(dir, 1, &t.seen[0], 1, c->action)
             && (i || entries_read(work, LINKS_DIR, &t.links));
        step.links = c->links;
        ok = ready && reason_good("K3 links", i, links_fault(&step, &t, &now), c->reason) && ok;
    }
    entries_free(&t.links);
    return ready && ok;
}

typedef struct {
    ChangeKind kind;
    const char *before, *after; /* the files of the builds before and after the change */
    const char *target;
    unsigned keys;
    unsigned starts[RULE_KEYS]; /* the starts of the build after the change */
} ChangeCase;

/* The second tool stays in the two directories, so its case is the last one. */
static const ChangeCase change_cases[] = {
    {CHANGE_SOURCE, GRAPH, GRAPH, "two", ACTIONS, {0, 1}},
    {CHANGE_COMMENT, DIAMOND, DIAMOND, "all", RULE_KEYS, {0, 1, 0, 0}},
    {CHANGE_TIMES, DIAMOND, DIAMOND, "all", RULE_KEYS, {0, 0, 0, 0}},
    {CHANGE_TOOL, DIAMOND, DIAMOND2, "all", RULE_KEYS, {1, 1, 1, 1}}
};

/* The starts of each action. A question mark: the reply does not give 0 or 1. */
static void starts_print(const Blob *reply, unsigned keys)
{
    char want[64];
    unsigned i, n;
    int found;
    for (i = 0; i < keys; ++i) {
        for (n = 0, found = 0; n < 2 && !found; n += !found) {
            snprintf(want, sizeof(want), "{\"slot\":%u,\"status\":\"Ok\",\"starts\":%u,", i, n);
            found = text_count(reply, want) == 1;
        }
        printf("%s%c", i ? "," : "", "01?"[n]);
    }
    putchar('\n');
}

/* A plain build after the change has the starts of the case. */
static int change_seen(unsigned n, const char *work, const char *who)
{
    const ChangeCase *c = change_cases + n;
    const char *why = "the build did not run";
    Command b;
    Outcome r;
    memset(&b, 0, sizeof(b));
    b.file = c->after;
    b.target = c->target;
    b.limit_ms = FAST_MS;
    if (build_run(work, &b, &r))
        why = r.code ? "the build is not good" : reply_starts_fault(&r.out, c->starts, c->keys);
    if (why) {
        printf("SETUP K8 change: case %u, %s: %s: ", n, who, why);
        starts_print(&r.out, c->keys);
    }
    if (r.code)
        outcome_print(who, &r, SHOWN_CONTROL);
    outcome_free(&r);
    return !why;
}

/* The seconds of the time of each source. */
static int times_read(const char *work, time_t *at)
{
    char name[64], path[S12_PATH];
    struct stat st;
    unsigned i;
    int ok = 1;
    for (i = 0; ok && i < SOURCES; ++i) {
        snprintf(name, sizeof(name), "source/src/%u.c", i + 1);
        ok = path_join(path, sizeof(path), work, name)
          && (!stat(path, &st) || setup_fault("cannot read the time", path));
        at[i] = ok ? st.st_mtime : 0;
    }
    return ok;
}

/* No action starts after a change of the times, and also when no time changed. So
   each time is compared with the time from before. */
static int times_changed(unsigned n, const char *work, const char *who, const time_t *was)
{
    time_t now[SOURCES];
    unsigned i, same = 0;
    int ok = times_read(work, now);
    for (i = 0; ok && i < SOURCES; ++i)
        same += now[i] == was[i];
    if (same)
        printf("SETUP K8 change: case %u, %s: %u sources have the time from before\n", n, who, same);
    return ok && !same;
}

/* Before the change source 2 has version 1, and each action of the file is in the
   cache. */
static int change_case_good(unsigned n, Track *t, const char *other)
{
    const ChangeCase *c = change_cases + n;
    time_t was[2][SOURCES];
    Row row;
    int seen;
    memset(&row, 0, sizeof(row));
    row.name = "change";
    row.change[0].kind = c->kind;
    if (!source_put(t->work, 2, 1) || !source_put(other, 2, 1)
        || !plain_build(t->work, c->before, c->target, SHOWN_CONTROL)
        || !plain_build(other, c->before, c->target, SHOWN_CONTROL)
        || !times_read(t->work, was[0]) || !times_read(other, was[1])
        || !change_apply(&row, 0, t, other)) {
        printf("SETUP K8 change: case %u is not ready\n", n);
        return 0;
    }
    seen = change_seen(n, t->work, "case");
    seen = change_seen(n, other, "twin") && seen;
    if (c->kind == CHANGE_TIMES) {
        seen = times_changed(n, t->work, "case", was[0]) && seen;
        seen = times_changed(n, other, "twin", was[1]) && seen;
    }
    return seen;
}

/* K8. Each change is in the directory of the case and in that of the twin. */
static int change_control(void)
{
    char work[S12_PATH], other[S12_PATH];
    Track t;
    unsigned i;
    int ok = 1, ready = work_make(work, "change.case") && work_make(other, "change.twin");
    memset(&t, 0, sizeof(t));
    t.work = work;
    for (i = 0; ready && i < COUNT(change_cases); ++i)
        ok = change_case_good(i, &t, other) && ok;
    return ready && ok;
}

#define BAD_STARTS "the build reply has a wrong number of starts of an action"
#define BAD_TOTAL "the build reply has a wrong total of starts"

typedef struct {
    unsigned keys;
    unsigned char decision[SLOTS];
    unsigned total;
    unsigned starts[SLOTS];
    const char *reason; /* NULL: no fault */
} StartsCase;

/* Case 4 is --check-det with one start of each tool. Cases 17 to 22 have eight
   actions, a hit in each even slot and one start in each odd slot. In the cases 18
   to 21 one of the slots 4 to 7 has wrong starts, and the total is right. */
static const StartsCase starts_cases[] = {
    {2, {1, 1}, 0, {0, 0}, NULL}, {2, {2, 2}, 2, {1, 1}, NULL},
    {2, {3, 3}, 4, {2, 2}, NULL}, {2, {1, 3}, 2, {0, 2}, NULL},
    {2, {3, 3}, 2, {1, 1}, BAD_STARTS}, {2, {3, 3}, 3, {2, 2}, BAD_TOTAL},
    {2, {3, 3}, 4, {2, 1}, BAD_STARTS}, {2, {2, 2}, 2, {1, 2}, BAD_STARTS},
    {2, {1, 1}, 0, {1, 0}, BAD_STARTS}, {2, {1, 3}, 2, {2, 0}, BAD_STARTS},
    {4, {2, 2, 2, 2}, 4, {1, 1, 1, 1}, NULL}, {4, {1, 2, 1, 1}, 1, {0, 1, 0, 0}, NULL},
    {4, {2, 2, 2, 2}, 4, {1, 1, 1, 2}, BAD_STARTS},
    {4, {2, 2, 2, 2}, 5, {1, 1, 1, 1}, BAD_TOTAL},
    {1, {2}, 1, {1}, NULL}, {1, {2}, 1, {2}, BAD_STARTS}, {1, {2}, 2, {1}, BAD_TOTAL},
    {8, {1, 2, 1, 2, 1, 2, 1, 2}, 4, {0, 1, 0, 1, 0, 1, 0, 1}, NULL},
    {8, {1, 2, 1, 2, 1, 2, 1, 2}, 4, {0, 1, 0, 1, 1, 1, 0, 1}, BAD_STARTS},
    {8, {1, 2, 1, 2, 1, 2, 1, 2}, 4, {0, 1, 0, 1, 0, 0, 0, 1}, BAD_STARTS},
    {8, {1, 2, 1, 2, 1, 2, 1, 2}, 4, {0, 1, 0, 1, 0, 1, 1, 1}, BAD_STARTS},
    {8, {1, 2, 1, 2, 1, 2, 1, 2}, 4, {0, 1, 0, 1, 0, 1, 0, 2}, BAD_STARTS},
    {8, {1, 2, 1, 2, 1, 2, 1, 2}, 5, {0, 1, 0, 1, 0, 1, 0, 1}, BAD_TOTAL}
};

/* The form of the reply is that of test/cli.c. */
static size_t starts_reply(char *text, size_t size, const StartsCase *c)
{
    size_t n = (size_t)snprintf(text, size, "{\"schema\":\"kiln-build-v1\",\"target\":\"two\","
                                            "\"slots\":[");
    unsigned i;
    for (i = 0; i < c->keys; ++i)
        n += (size_t)snprintf(text + n, size - n, "%s[\"%c\",%u]", i ? "," : "", 'a' + i, i);
    n += (size_t)snprintf(text + n, size - n, "],\"status\":\"Ok\",\"starts\":%u,\"executed\":[],"
                                              "\"hit\":[],\"steps\":[", c->total);
    for (i = 0; i < c->keys; ++i)
        n += (size_t)snprintf(text + n, size - n, "%s{\"slot\":%u,\"status\":\"Ok\","
                                                  "\"starts\":%u,\"decision\":null}",
                              i ? "," : "", i, c->starts[i]);
    return n + (size_t)snprintf(text + n, size - n, "]}\n");
}

/* K4, the starts with two, four, one and eight actions. */
static int starts_control(void)
{
    static Entries e;
    const StartsCase *c;
    char text[1024];
    Blob b, reply;
    unsigned i, j;
    int ok = 1;
    reply.p = (unsigned char *)text;
    for (i = 0; i < COUNT(starts_cases); ++i) {
        c = starts_cases + i;
        rule_make(&b, &e, LINKS_NEW, c->keys);
        for (j = 0; j < c->keys; ++j)
            rule_statement[RULE_DECISIONS + 8*j] = c->decision[j];
        reply.n = starts_reply(text, sizeof(text), c);
        ok = reason_good("K4 starts", i, starts_fault(&b, &reply, c->keys), c->reason) && ok;
    }
    return ok;
}

#define BAD_ACTIONS "the twin has a wrong number of actions"
#define BAD_WORD "the output of the twin does not have the word of the row"

typedef struct {
    Step step;
    unsigned keys;    /* the field of the row. 0: ACTIONS, and the number is not tested */
    const char *word; /* the field of the row. NULL: not tested */
    const char *err;  /* the error stream of the twin. NULL: no bytes */
    StartsCase reply; /* the output of the twin and the result. No decision is used */
} TwinCase;

#define TWICE_RUN {ARG_SESSION | ARG_DET, 0, 0, "Proof", PROOF_MS, LINKS_NEW}
#define TWICE_MIXED {ARG_SESSION | ARG_DET, 0, 0, "Proof", PROOF_MS, LINKS_MIXED}
#define CUT {ARG_SESSION, 0, 0, "Proof", PROOF_MS, LINKS_CUT}

/* Cases 0 to 9 are good. MISSING has LINKS_SAME: its starts are not tested, but
   the number of actions is, if the row gives it. */
static const TwinCase twin_cases[] = {
    {FIRST, 0, NULL, NULL, {2, {0}, 2, {1, 1}, NULL}},
    {LINKED, 0, NULL, NULL, {2, {0}, 0, {0, 0}, NULL}},
    {MIXED, 0, NULL, NULL, {2, {0}, 1, {0, 1}, NULL}},
    {TWICE_RUN, 0, NULL, NULL, {2, {0}, 4, {2, 2}, NULL}},
    {TWICE_MIXED, 0, NULL, NULL, {2, {0}, 2, {0, 2}, NULL}},
    {CUT, 4, NULL, NULL, {4, {0}, 1, {0, 1, 0, 0}, NULL}},
    {MISSING, 0, NULL, NULL, {3, {0}, 1, {0, 0, 1}, NULL}},
    {MISSING, 3, NULL, NULL, {3, {0}, 1, {0, 0, 1}, NULL}},
    {MISSING, 0, "DUP_OUTPUT", "error DUP_OUTPUT\n", {1, {0}, 1, {1}, NULL}},
    {FIRST, 1, "kiln-build-v1", NULL, {1, {0}, 1, {1}, NULL}},
    {LINKED, 0, NULL, NULL, {2, {0}, 1, {1, 0}, BAD_STARTS}},
    {LINKED, 0, NULL, NULL, {2, {0}, 1, {0, 1}, BAD_STARTS}},
    {MIXED, 0, NULL, NULL, {2, {0}, 2, {1, 1}, BAD_STARTS}},
    {CUT, 4, NULL, NULL, {4, {0}, 2, {0, 1, 0, 1}, BAD_STARTS}},
    {TWICE_RUN, 0, NULL, NULL, {2, {0}, 2, {1, 1}, BAD_STARTS}},
    {TWICE_RUN, 0, NULL, NULL, {2, {0}, 3, {2, 2}, BAD_TOTAL}},
    {FIRST, 0, NULL, NULL, {2, {0}, 4, {2, 2}, BAD_STARTS}},
    {FIRST, 0, NULL, NULL, {3, {0}, 3, {1, 1, 1}, BAD_STARTS}},
    {FIRST, 4, NULL, NULL, {2, {0}, 2, {1, 1}, BAD_ACTIONS}},
    {MISSING, 4, NULL, NULL, {3, {0}, 3, {1, 1, 1}, BAD_ACTIONS}},
    {MISSING, 1, NULL, NULL, {2, {0}, 2, {1, 1}, BAD_ACTIONS}},
    {MISSING, 0, "DUP_OUTPUT", "error CYCLE\n", {1, {0}, 1, {1}, BAD_WORD}},
    {MISSING, 0, "DUP_OUTPUT", NULL, {1, {0}, 1, {1}, BAD_WORD}},
    {FIRST, 1, "DUP_OUTPUT", NULL, {1, {0}, 1, {1}, BAD_WORD}}
};

/* K5. The number of actions comes first, then the starts, then the word. */
static int twin_control(void)
{
    const TwinCase *c;
    char text[512];
    Row row;
    Outcome twin;
    unsigned i;
    int ok = 1;
    memset(&row, 0, sizeof(row));
    memset(&twin, 0, sizeof(twin));
    twin.out.p = (unsigned char *)text;
    for (i = 0; i < COUNT(twin_cases); ++i) {
        c = twin_cases + i;
        row.keys = c->keys;
        row.word = c->word;
        twin.out.n = starts_reply(text, sizeof(text), &c->reply);
        twin.err.p = (unsigned char *)c->err;
        twin.err.n = c->err ? strlen(c->err) : 0;
        ok = reason_good("K5 twin", i, twin_fault(&row, &c->step, &twin), c->reply.reason) && ok;
    }
    return ok;
}

#define BAD_ENTRY "there is a file in the actions directory"

/* K7. The actions directory is absent, then empty, then it has one file. The
   file has a temporary name, because a part of an entry is a fault too. */
static int no_entry_control(void)
{
    static const Row row = {"after", PREP_NONE, GRAPH, "paused", NULL, {NO_STEP}, AFTER_NO_ENTRY};
    static const Entries before;
    static const Blob none;
    char work[S12_PATH], dir[S12_PATH];
    int ok, ready = path_join(work, sizeof(work), root, "after.case")
                 && path_join(dir, sizeof(dir), work, ACTIONS_DIR)
                 && folder(root, "after.case", 0700) && folder(work, "output", 0700)
                 && folder(work, "output/.kiln", 0700);
    ok = ready && reason_good("K7 entry", 0, after_fault(work, &row, &before), NULL);
    ready = ready && folder(work, ACTIONS_DIR, 0700);
    ok = ready && reason_good("K7 entry", 1, after_fault(work, &row, &before), NULL) && ok;
    ready = ready && file_put(dir, ".kiln~1.0", &none, 0600);
    return ready && reason_good("K7 entry", 2, after_fault(work, &row, &before), BAD_ENTRY) && ok;
}

/* The smallest proof file: the header, the length word and the magic of the
   proof. */
enum { RULE_PROOF = 56 };
#define BAD_PROOF "the proof file has a wrong length"

typedef struct {
    size_t n, proof_bytes;
    const char *reason; /* NULL: no fault */
} ProofCase;

static const ProofCase proof_cases[] = {
    {RULE_PROOF + 1, RULE_PROOF + 1, NULL},
    {RULE_PROOF, RULE_PROOF + 1, BAD_PROOF},
    {RULE_PROOF + 2, RULE_PROOF + 1, BAD_PROOF},
    {RULE_PROOF + 2, 0, NULL}
};

/* K6. The length word is correct in each case. */
static int proof_control(void)
{
    unsigned char p[RULE_PROOF + 2];
    Blob b;
    unsigned i;
    int ok = 1;
    rule_session(&rule_now, 'c', 'd');
    memset(p, 0, sizeof(p));
    memcpy(p, "KILNPRF1\1\0\0", 12);
    hex_bytes(rule_now.session, p + 12);
    memcpy(p + 48, "KILNSTK2", 8);
    b.p = p;
    for (i = 0; i < COUNT(proof_cases); ++i) {
        b.n = proof_cases[i].n;
        p[44] = (unsigned char)(b.n - 48);
        ok = reason_good("K6 proof", i, proof_fault(&b, &rule_now, proof_cases[i].proof_bytes),
                         proof_cases[i].reason) && ok;
    }
    return ok;
}

#define BAD_LINE "langc verify did not give the Accepted line"
#define BAD_EXIT "langc verify has a wrong exit"
#define BAD_REPLAY "the second langc verify with --record did not give SESSION_REPLAY"
#define BAD_REPLAY_EXIT "the second langc verify with --record has a wrong exit"
#define BAD_RECORDS "the records directory does not have one name for each proof"

/* The first reply has the word FirstUse and one link. */
static int replies_control(void)
{
    char text[320];
    Outcome first, again;
    int ok;
    memset(&first, 0, sizeof(first));
    memset(&again, 0, sizeof(again));
    rule_session(&rule_now, 'c', 'd');
    first.out.p = (unsigned char *)text;
    first.out.n = (size_t)snprintf(text, sizeof(text),
                                   "{\"schema\":\"kiln-verify-v1\",\"result\":\"Accepted\","
                                   "\"run\":\"%s\",\"session\":\"%s\",\"record\":\"FirstUse\","
                                   "\"links\":1}\n", rule_now.run, rule_now.session);
    ok = reason_good("accepted", 0, accepted_fault(&first, &rule_now, "FirstUse", 1), NULL);
    ok = reason_good("accepted", 1, accepted_fault(&first, &rule_now, "Unchecked", 1), BAD_LINE)
      && ok;
    ok = reason_good("accepted", 2, accepted_fault(&first, &rule_now, "FirstUse", 0), BAD_LINE)
      && ok;
    first.code = 1;
    ok = reason_good("accepted", 3, accepted_fault(&first, &rule_now, "FirstUse", 1), BAD_EXIT)
      && ok;
    ok = reason_good("replay", 0, replay_fault(&first), BAD_REPLAY) && ok;
    ok = refusal_line(&again.out, "SESSION_REPLAY", NULL)
      && reason_good("replay", 1, replay_fault(&again), BAD_REPLAY_EXIT) && ok;
    again.code = 1;
    ok = reason_good("replay", 2, replay_fault(&again), NULL) && ok;
    outcome_free(&again);
    return ok;
}

typedef struct {
    unsigned names;     /* 1: the session, 2: the maker, 4: a temporary name */
    const char *reason; /* NULL: no fault */
} RecordsCase;

static const RecordsCase records_cases[] = {
    {3, NULL}, {5, BAD_RECORDS}, {6, BAD_RECORDS}, {7, BAD_RECORDS}
};

static int records_make(const char *dir, const char *const *name, unsigned names)
{
    static const Blob none = {NULL, 0};
    char path[S12_PATH];
    unsigned i;
    int ok = 1;
    for (i = 0; ok && i < 3; ++i)
        ok = path_join(path, sizeof(path), dir, name[i])
          && (entry_remove(AT_FDCWD, path) || setup_fault("cannot remove", path))
          && (!(names >> i & 1) || file_make(AT_FDCWD, path, &none, 0600));
    return ok;
}

/* The second step has no proof, so it has no name. */
static int records_control(void)
{
    static Track t;
    const char *name[] = {rule_now.run, t.seen[0].run, ".kiln~1.0"};
    char work[S12_PATH], dir[S12_PATH];
    unsigned i;
    int ok = 1, ready = path_join(work, sizeof(work), root, "rules") && folder(root, "rules", 0700)
                     && folder(work, RECORDS_DIR, 0700)
                     && path_join(dir, sizeof(dir), work, RECORDS_DIR);
    rule_session(&rule_now, 'c', 'd');
    rule_session(&t.seen[0], 'a', 'b');
    memset(t.seen[1].run, 'e', 64);
    t.work = work;
    t.count = 2;
    for (i = 0; ready && i < COUNT(records_cases); ++i)
        ok = records_make(dir, name, records_cases[i].names)
          && reason_good("records", i, records_fault(&t, &rule_now), records_cases[i].reason)
          && ok;
    return ready && ok;
}

/* Each control runs, so each one can show its fault. */
static int rules_good(void)
{
    int tags = tags_control(), starts = starts_control(), statement = statement_control();
    int linked = linked_control(), makers = makers_control();
    int entries = entries_control(), links = links_control(), proof = proof_control();
    int change = change_control(), replies = replies_control(), records = records_control();
    int twin = twin_control(), no_entry = no_entry_control();
    return tags && starts && statement && linked && makers && entries && links && proof && change
        && replies && records && twin && no_entry;
}

/* The two lists. Two rows of one case have a letter after the name. */

static int in_rows(const char *name)
{
    unsigned i;
    int found = 0;
    for (i = 0; i < COUNT(rows); ++i)
        found = found || !strncmp(rows[i].name, name, 3);
    return found;
}

static int in_real(const char *name)
{
    unsigned i;
    int found = 0;
    for (i = 0; i < COUNT(needs_real); ++i)
        found += !strcmp(needs_real[i].name, name);
    return found;
}

static int names_good(void)
{
    unsigned i;
    int ok = COUNT(all_names) == 29;
    for (i = 0; i < COUNT(all_names); ++i) {
        if (in_rows(all_names[i]) + in_real(all_names[i]) != 1) {
            printf("SETUP names: %s is not in exactly one list\n", all_names[i]);
            ok = 0;
        }
    }
    return ok;
}

static void lists_print(void)
{
    unsigned i;
    for (i = 0; i < COUNT(needs_real); ++i)
        printf("NEEDS-REAL %s: %s\n", needs_real[i].name, needs_real[i].why);
}

/* 1 for a failure. */
static unsigned result_print(const char *name, int ok)
{
    if (ok)
        printf("ok %s\n", name);
    fflush(stdout);
    return ok ? 0 : 1;
}

static int row_known(const char *name)
{
    unsigned i;
    int found = 0;
    for (i = 0; i < COUNT(rows); ++i)
        found = found || !strcmp(rows[i].name, name);
    for (i = 0; i < COUNT(usages); ++i)
        found = found || !strcmp(usages[i].name, name);
    return found;
}

/* The names on the command line, each one the complete name of a row or of a
   usage error. */
static int chosen_good(char **names, int count)
{
    int i, ok = 1;
    for (i = 0; i < count; ++i)
        ok = (row_known(names[i]) || setup_fault("no row has this name", names[i])) && ok;
    return ok;
}

/* Without a name each row is chosen. */
static int row_chosen(const char *name, char **names, int count)
{
    int i, found = !count;
    for (i = 0; i < count; ++i)
        found = found || !strcmp(names[i], name);
    return found;
}

/* The change of a link entry needs the entry of a session. */
static int change_linked(const Row *row)
{
    unsigned i;
    int found = 0;
    for (i = 0; i < COUNT(row->change); ++i)
        found = found || row->change[i].kind == CHANGE_BYTES || row->change[i].kind == CHANGE_MODE;
    return found;
}

/* A usage error has no twin. */
static int twins_good(char **names, int count)
{
    unsigned i;
    int ok = 1;
    for (i = 0; i < COUNT(usages); ++i)
        ok = (!row_chosen(usages[i].name, names, count)
              || setup_fault("a usage error has no twin", usages[i].name)) && ok;
    for (i = 0; i < COUNT(rows); ++i)
        ok = (!row_chosen(rows[i].name, names, count) || !change_linked(rows + i)
              || setup_fault("the change of this row needs a session", rows[i].name)) && ok;
    return ok;
}

static int rows_run(char **names, int count, int twins)
{
    unsigned i, ran = 0, failed = 0;
    for (i = 0; i < COUNT(usages); ++i) {
        if (row_chosen(usages[i].name, names, count)) {
            failed += result_print(usages[i].name, usage_check(usages + i));
            ++ran;
        }
    }
    for (i = 0; i < COUNT(rows); ++i) {
        if (row_chosen(rows[i].name, names, count)) {
            failed += result_print(rows[i].name, row_run(rows + i, twins));
            ++ran;
        }
    }
    lists_print();
    if (count)
        printf("partial: %u of %u rows\n", ran, (unsigned)(COUNT(usages) + COUNT(rows)));
    printf("s12 session: %u checks, %u failed, %u need a real proof or a fault\n",
           ran, failed, (unsigned)COUNT(needs_real));
    if (twins)
        puts("twins only: no session ran");
    return failed ? 1 : 0;
}

int main(int argc, char **argv)
{
    char **names;
    int count, twins, result = 2;
    twins = argc > 2 && !strcmp(argv[2], "twins");
    if (argc < 2 || (twins && argc == 3)) {
        fputs("usage: s12-session-test BUILD [ROW ...]\n"
              "       s12-session-test BUILD twins ROW [ROW ...]\n", stderr);
        return 2;
    }
    names = argv + 2 + twins;
    count = argc - 2 - twins;
    if (!geteuid()) {
        puts("SETUP: a mode has no effect for root\nno case ran");
        return 2;
    }
    if (names_good() && chosen_good(names, count) && (!twins || twins_good(names, count))
        && world_make(argv[1]) && control_run() && rules_good())
        result = rows_run(names, count, twins);
    else
        printf("SETUP control: %s\nno case ran\n", fault);
    world_remove();
    return result;
}
