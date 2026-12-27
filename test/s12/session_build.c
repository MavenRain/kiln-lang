/* The cases of langc build --session. The working directory is the tree and
   the first argument is its build directory. Each case has a work directory
   and a twin. The twin gets the same commands without --session, and its
   output is the first part of the output that the case must give. More
   arguments are names of rows. Then only these rows run. */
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
/* Each target with a proof has two actions. The sizes are those of SESSION.md. */
enum { ACTIONS = 2, LINK_SIZE = 204, S9_CAP = 32768, PROOF_CAP = 7227904 };
/* The end of an S9 statement: three option words, two words for each slot and
   four digests. */
enum { SLOTS = 8, S9_TAIL = 12 + 8*SLOTS + 128 };

static char langc[S12_PATH], root[S12_PATH];
static int root_fd = -1;
static Blob tool;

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
    Entries links;
} Track;

/* The build files. Each one is the tool, then the head, then its rules. */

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

/* Version 0 of a source has no bytes. */
static int source_put(const char *work, unsigned index, unsigned version)
{
    char name[64], text[64];
    Blob b;
    snprintf(name, sizeof(name), "source/src/%u.c", index);
    snprintf(text, sizeof(text), "int s%u = %u;\n", index, version);
    b.p = (unsigned char *)text;
    b.n = version ? strlen(text) : 0;
    return file_put(work, name, &b, 0600);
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

static int file_text(const char *name, const char *rules)
{
    char hex[65], line[256];
    Blob b = {NULL, 0};
    int ok;
    sha3_256(hex, tool.p, tool.n);
    snprintf(line, sizeof(line),
             "def h : Digest := digest \"%.64s\"\n"
             "tool cc : Tool := program \"/tools/cc\" h true\n", hex);
    ok = blob_add(&b, line, strlen(line)) && blob_add(&b, head_text, strlen(head_text))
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
      && file_read(AT_FDCWD, root, &tool);
    root[0] = 0;
    ok = ok && folder(build, name, 0700) && path_join(root, sizeof(root), build, name);
    root_fd = ok ? open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC) : -1;
    ok = ok && (root_fd >= 0 || setup_fault("cannot open", root))
      && file_text(GRAPH, graph_text) && file_text(CYCLE, cycle_text)
      && file_text(TWICE, twice_text);
    return ok;
}

static void world_remove(void)
{
    if (root_fd >= 0)
        close(root_fd);
    if (root[0] && !tree_remove(root))
        printf("note: cannot remove %s\n", root);
    blob_free(&tool);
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
    return links == LINKS_USED || (links == LINKS_MIXED && !slot);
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
static const char *options_fault(const Blob *b, size_t at, const Step *s)
{
    size_t force = s->args & ARG_FORCE ? 1 : 0, repeat = s->args & ARG_DET ? 1 : 0;
    size_t ran = repeat ? 3 : 2, want, i;
    int ok = 1;
    if (word_at(b, at) != 0)
        return "the S9 statement has a wrong mode";
    if (word_at(b, at + 4) != force || word_at(b, at + 8) != repeat)
        return "the S9 statement has a wrong force or repeat word";
    for (i = 0; i < SLOTS; ++i) {
        want = i >= ACTIONS ? 0 : slot_hit(s->links, i) ? 1 : ran;
        ok = ok && word_at(b, at + 12 + 8*i) == want && word_at(b, at + 16 + 8*i) == 0;
    }
    return ok ? NULL : "the S9 statement has a wrong decision or found mask";
}

/* Fields 1 to 9 of a session statement. It has a link to the maker for each hit
   of the step. The test looks only at the magic and the options of the S9
   statement. */
static const char *statement_fault(const Blob *b, const Step *s, const Session *now,
                                   const Session *maker)
{
    unsigned char run[32];
    const char *why;
    size_t n, links = hits_before(s->links, ACTIONS), at, i;
    int ok = 1;
    if (b->n < 88 || memcmp(b->p, "KILNSES1\1\0\0", 12))
        return "the statement has a wrong magic or version";
    if (!hex_bytes(now->run, run) || memcmp(b->p + 12, run, 32))
        return "the statement has a different run identifier";
    n = word_at(b, 44);
    if (n < 8 + S9_TAIL || n > S9_CAP || b->n != 88 + n + 32*ACTIONS + 72*links)
        return "the statement has a wrong length";
    if (memcmp(b->p + 48, "KILNAIR1", 8))
        return "the statement has no S9 statement";
    why = options_fault(b, 48 + n - S9_TAIL, s);
    if (why)
        return why;
    at = 52 + n + 32*ACTIONS;
    if (word_at(b, 48 + n) != ACTIONS || word_at(b, at) != links)
        return "the statement has a wrong number of actions or links";
    for (i = 0; i < ACTIONS; ++i) {
        ok = ok && (!slot_hit(s->links, i)
                    || link_is(b, at + 4 + 72*hits_before(s->links, i), i, maker));
    }
    return ok ? NULL : "a link of the statement is not to the maker";
}

static const char *proof_fault(const Blob *b, const Session *now)
{
    unsigned char digest[32];
    if (b->n < 56 || b->n > PROOF_CAP || word_at(b, 44) != b->n - 48)
        return "the proof file has a wrong length";
    if (memcmp(b->p, "KILNPRF1\1\0\0", 12) || memcmp(b->p + 48, "KILNSTK2", 8))
        return "the proof file has a wrong magic or version";
    if (!hex_bytes(now->session, digest) || memcmp(b->p + 12, digest, 32))
        return "the proof file has a different session digest";
    return NULL;
}

/* The two files of the session that the line shows. */
static const char *pair_fault(const char *work, const Step *step, Session *now,
                              const Session *maker)
{
    const char *why = NULL;
    Blob s = {NULL, 0}, p = {NULL, 0};
    char hash[65];
    if (!made_read(work, now->run, "statement", &s) || !made_read(work, now->run, "proof", &p))
        why = "the statement or the proof file is not there";
    if (!why) {
        hash_text(hash, &s);
        hash_text(now->proof, &p);
        why = strcmp(hash, now->session) ? "the session digest is not that of the statement"
                                         : statement_fault(&s, step, now, maker);
    }
    if (!why)
        why = proof_fault(&p, now);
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
static const char *entries_fault(const Entries *found, const Entries *before, const Session *now)
{
    const char *why = found->count == ACTIONS ? NULL : "not one link entry for each action";
    unsigned i;
    for (i = 0; !why && i < found->count; ++i)
        why = link_fault(found, i, now);
    for (i = 0; !why && i < ACTIONS; ++i)
        why = link_slot(found, i, now) < ENTRY_MAX ? NULL
                                                   : "no link entry has the slot of an action";
    for (i = 0; !why && i < before->count; ++i)
        why = link_name(found, before->name[i]) < ENTRY_MAX ? NULL
                                                            : "a link entry has a new name";
    return why;
}

/* Each old entry, and one new entry of this session for each action that ran. */
static const char *entries_mixed_fault(const Entries *found, const Entries *before,
                                       const Session *now, Links links)
{
    const size_t ran = ACTIONS - hits_before(links, ACTIONS);
    const char *why = NULL;
    unsigned i;
    if (found->count != before->count + ran)
        why = "not one new link entry for each action that ran";
    for (i = 0; !why && i < before->count; ++i)
        why = link_stays(found, before, i) ? NULL : "an old link entry is gone or changed";
    for (i = 0; !why && i < found->count; ++i)
        why = link_name(before, found->name[i]) < ENTRY_MAX ? NULL : link_fault(found, i, now);
    for (i = 0; !why && i < ACTIONS; ++i) {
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
        why = links == LINKS_MIXED ? entries_mixed_fault(&found, &t->links, now, links)
                                   : entries_fault(&found, &t->links, now);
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
                          Links links)
{
    const size_t link = 56 + word_at(b, 44) + 32*ACTIONS + 72*hits_before(links, i);
    unsigned k = 0;
    if (!slot_hit(links, i))
        return link_slot(e, i, now);
    while (k < e->count && (e->bytes[k].n != LINK_SIZE
                            || memcmp(e->bytes[k].p + 72, b->p + link + 4, 68)))
        ++k;
    return k < e->count ? k : ENTRY_MAX;
}

static const char *tags_fault(const Blob *b, const Entries *e, const Session *now, Links links)
{
    const size_t tags = 52 + word_at(b, 44);
    size_t i;
    unsigned k;
    int ok = 1;
    for (i = 0; ok && i < ACTIONS; ++i) {
        k = tag_entry(b, e, i, now, links);
        ok = k < ENTRY_MAX && tag_is(b->p + tags + 32*i, &e->bytes[k]);
    }
    return ok ? NULL : "the link tag of an action is not that of its link entry";
}

/* The starts in the build reply, see RUN.md. A hit (decision 1) has no start,
   decision 2 has one and decision 3 has two. The total is the sum. */
static const char *starts_fault(const Blob *b, const Blob *reply)
{
    const size_t at = 48 + word_at(b, 44) - S9_TAIL + 12;
    char want[80];
    unsigned i, starts, total = 0;
    int ok = text_count(reply, "\"starts\":") == ACTIONS + 1;
    for (i = 0; i < ACTIONS; ++i) {
        starts = (unsigned)word_at(b, at + 8*i) - 1;
        snprintf(want, sizeof(want), "{\"slot\":%u,\"status\":\"Ok\",\"starts\":%u,\"decision\":",
                 i, starts);
        ok = ok && text_count(reply, want) == 1;
        total += starts;
    }
    if (!ok)
        return "the build reply has a wrong number of starts of an action";
    snprintf(want, sizeof(want), "],\"status\":\"Ok\",\"starts\":%u,\"executed\":", total);
    return text_count(reply, want) == 1 ? NULL : "the build reply has a wrong total of starts";
}

static const char *links_fault(const Step *s, Track *t, const Session *now)
{
    switch (s->links) {
    case LINKS_SAME:
    case LINKS_USED:
        return links_same_fault(t);
    case LINKS_NEW:
    case LINKS_MIXED:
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
        why = starts_fault(&b, reply);
    if (!why)
        why = links_fault(s, t, now);
    if (!why && s->links != LINKS_SAME)
        why = tags_fault(&b, &t->links, now, s->links);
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

/* The files after a step with a good session line. The maker of each link is the
   first session, because a hit makes no new entry. */
static const char *files_fault(const Step *s, Track *t, Session *now, const Blob *out)
{
    const char *why = run_is_new(t, now) ? NULL : "the run identifier is not new";
    if (!why && now->session[0])
        why = pair_fault(t->work, s, now, &t->seen[0]);
    if (!why && now->session[0])
        why = verify_fault(t, now, hits_before(s->links, ACTIONS));
    if (!why)
        why = now->session[0] ? rules_fault(s, t, now, out) : links_fault(s, t, now);
    if (why)
        return why;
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
    }
    return "unknown check";
}

/* The change after step 1: the link entry of slot 0, or source 2. */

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

static int change_apply(const Row *row, Track *t, const char *other)
{
    const Change *c = &row->change;
    unsigned i = link_slot(&t->links, 0, &t->seen[0]);
    char dir[S12_PATH];
    if (c->kind == CHANGE_NONE)
        return 1;
    if (c->kind == CHANGE_SOURCE)
        return source_put(t->work, 2, 2) && source_put(other, 2, 2);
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

/* 1: good. 0: a failure or a setup fault. The caller looks at `fault`. */
static int step_run(const Row *row, unsigned i, Track *t, const char *other)
{
    const Step *s = &row->step[i];
    const char *why = NULL;
    Command c;
    Outcome r, twin;
    Session now;
    int ok;
    memset(&now, 0, sizeof(now));
    memset(&r, 0, sizeof(r));
    memset(&twin, 0, sizeof(twin));
    c.file = row->file;
    c.target = row->target;
    c.mark = row->mark;
    c.stop_output = 0;
    c.lost = row->lost;
    c.limit_ms = s->limit_ms;
    c.args = s->args & ~ARG_SESSION;
    ok = build_run(other, &c, &twin) && twin_good(s, &twin);
    c.args = s->args;
    c.stop_output = row->stop_output;
    ok = ok && build_run(t->work, &c, &r);
    if (ok)
        why = step_fault(s, &twin, &r, &now);
    if (ok && !why && s->reason)
        why = files_fault(s, t, &now, &r.out);
    if (why)
        step_print(row, i, why, &twin, &r);
    outcome_free(&r);
    outcome_free(&twin);
    return ok && !why;
}

static int after_run(const Row *row, const char *work, const Entries *before)
{
    const char *why = after_fault(work, row, before);
    if (why)
        printf("FAIL %s after the last step: %s\n", row->name, why);
    return !why;
}

static int row_run(const Row *row)
{
    char work[S12_PATH], other[S12_PATH], name[64];
    Entries before;
    Track t;
    unsigned i;
    int ok;
    memset(&t, 0, sizeof(t));
    t.work = work;
    before.count = 0;
    fault[0] = 0;
    snprintf(name, sizeof(name), "%s.case", row->name);
    ok = work_make(work, name) && folder(work, RECORDS_DIR, 0700);
    snprintf(name, sizeof(name), "%s.twin", row->name);
    ok = ok && work_make(other, name) && prepare(work, row) && prepare(other, row)
      && entries_read(work, ACTIONS_DIR, &before);
    for (i = 0; ok && i < STEPS; ++i) {
        ok = !row->step[i].limit_ms || step_run(row, i, &t, other);
        ok = ok && (i || change_apply(row, &t, other));
    }
    ok = ok && after_run(row, work, &before);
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
   and the build reply. */

enum { RULE_S9 = 8 + S9_TAIL, RULE_DECISIONS = 48 + 8 + 12, RULE_TAGS = 52 + RULE_S9 };
enum { RULE_LINKS = RULE_TAGS + 32*ACTIONS + 4, RULE_SIZE = RULE_LINKS + 72*ACTIONS + 32 };

static unsigned char rule_statement[RULE_SIZE], rule_bytes[ACTIONS + 1][LINK_SIZE];
/* The maker of each hit, and the session of the statement. */
static Session rule_maker, rule_now;

static void rule_session(Session *s, char run, char session)
{
    memset(s->run, run, 64);
    memset(s->session, session, 64);
}

/* The entry of action i. The mixed case has an old entry before it. */
static unsigned rule_index(Links links, unsigned i)
{
    return links == LINKS_MIXED ? i + 1 : ACTIONS - 1 - i;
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
static void rule_make(Blob *b, Entries *e, Links links)
{
    const size_t hits = hits_before(links, ACTIONS);
    unsigned char text[68], *link = rule_statement + RULE_LINKS;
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
    rule_statement[RULE_TAGS - 4] = ACTIONS;
    rule_statement[RULE_LINKS - 4] = (unsigned char)hits;
    memcpy(text, "K12T", 4);
    for (i = 0; i < ACTIONS; ++i) {
        hit = slot_hit(links, i);
        k = rule_index(links, i);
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
        rule_entry(e, 0, &rule_maker, 1, ACTIONS);
    e->count = links == LINKS_MIXED ? ACTIONS + 1 : ACTIONS;
    b->p = rule_statement;
    b->n = RULE_LINKS + 72*hits + 32;
}

static int tag_change_seen(unsigned char *byte, const Blob *b, const Entries *e, Links links)
{
    int seen;
    *byte ^= 1;
    seen = tags_fault(b, e, &rule_now, links) != NULL;
    *byte ^= 1;
    return seen;
}

/* One byte changes for each action: in the tag, in B, in the maker, in the slot
   and in l. */
static int tags_case_good(Links links)
{
    static const unsigned char at[] = {71, 72, 136, 140};
    static Entries e;
    Blob b;
    unsigned i, j;
    int ok;
    rule_make(&b, &e, links);
    ok = !tags_fault(&b, &e, &rule_now, links);
    for (i = 0; i < ACTIONS; ++i) {
        ok = ok && tag_change_seen(rule_statement + RULE_TAGS + 32*i + 31, &b, &e, links);
        for (j = 0; j < COUNT(at); ++j)
            ok = ok && tag_change_seen(rule_bytes[rule_index(links, i)] + at[j], &b, &e, links);
    }
    return ok;
}

static int tags_control(void)
{
    static const Links kinds[] = {LINKS_NEW, LINKS_USED, LINKS_MIXED};
    unsigned i;
    int ok = 1;
    for (i = 0; i < COUNT(kinds); ++i) {
        if (!tags_case_good(kinds[i])) {
            printf("SETUP tags: the rule of the link tags has a wrong result for case %u\n", i);
            ok = 0;
        }
    }
    return ok;
}

/* A control needs the exact reason, so that no other rule hides the fault. */
static int reason_good(const char *control, unsigned i, const char *why, const char *want)
{
    int ok = why && want ? !strcmp(why, want) : why == want;
    if (!ok)
        printf("SETUP %s: case %u has the result: %s\n", control, i, why ? why : "no fault");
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

/* The rule wants the same slot in the maker, so each link gets it here. */
static int statement_control(void)
{
    static Entries e;
    const StatementCase *c;
    Blob b;
    unsigned i, j;
    int ok = 1;
    for (i = 0; i < COUNT(statement_cases); ++i) {
        c = statement_cases + i;
        rule_make(&b, &e, c->made);
        for (j = 0; j < hits_before(c->made, ACTIONS); ++j)
            rule_statement[RULE_LINKS + 72*j + 68] = rule_statement[RULE_LINKS + 72*j];
        for (j = 0; j < c->size; ++j)
            rule_statement[c->at + j] ^= c->mask;
        ok = reason_good("statement", i, statement_fault(&b, &c->step, &rule_now, &rule_maker),
                         c->reason) && ok;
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
        rule_make(&b, &found, LINKS_MIXED);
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
        ok = reason_good("entries", i, entries_mixed_fault(&found, &before, &rule_now, LINKS_MIXED),
                         c->reason) && ok;
    }
    return ok;
}

/* A plain build after the change: slot 0 is a hit and slot 1 starts. */
static int change_seen(const char *work)
{
    Command c;
    Outcome r;
    int ok;
    memset(&c, 0, sizeof(c));
    c.file = GRAPH;
    c.target = "two";
    c.limit_ms = FAST_MS;
    ok = build_run(work, &c, &r) && !r.code
      && text_count(&r.out, "{\"slot\":0,\"status\":\"Ok\",\"starts\":0,") == 1
      && text_count(&r.out, "{\"slot\":1,\"status\":\"Ok\",\"starts\":1,") == 1;
    outcome_free(&r);
    return ok;
}

/* The change of source 2 is in the case and in the twin. */
static int change_control(void)
{
    static const Row row = {"change", PREP_NONE, GRAPH, "two", NULL, {FIRST, MIXED, NO_STEP},
                            AFTER_ANY, {CHANGE_SOURCE, NULL, 0}};
    char work[S12_PATH], other[S12_PATH];
    Track t;
    int ok;
    memset(&t, 0, sizeof(t));
    t.work = work;
    ok = work_make(work, "change.case") && work_make(other, "change.twin")
      && plain_build(work, GRAPH, "two", SHOWN_CONTROL)
      && plain_build(other, GRAPH, "two", SHOWN_CONTROL) && change_apply(&row, &t, other)
      && change_seen(work) && change_seen(other);
    if (!ok)
        puts("SETUP change: source 2 does not change in the case and in the twin");
    return ok;
}

typedef struct {
    unsigned char decision[ACTIONS];
    unsigned total;
    unsigned starts[ACTIONS];
    int good;
} StartsCase;

/* The case after the good ones is --check-det with one start of each tool. */
static const StartsCase starts_cases[] = {
    {{1, 1}, 0, {0, 0}, 1}, {{2, 2}, 2, {1, 1}, 1}, {{3, 3}, 4, {2, 2}, 1},
    {{1, 3}, 2, {0, 2}, 1}, {{3, 3}, 2, {1, 1}, 0}, {{3, 3}, 3, {2, 2}, 0},
    {{3, 3}, 4, {2, 1}, 0}, {{2, 2}, 2, {1, 2}, 0}, {{1, 1}, 0, {1, 0}, 0},
    {{1, 3}, 2, {2, 0}, 0}
};

/* The form of the reply is that of test/cli.c. */
static int starts_case_good(const StartsCase *c)
{
    static Entries e;
    char text[512];
    Blob b, reply;
    unsigned i;
    int n = snprintf(text, sizeof(text),
                     "{\"schema\":\"kiln-build-v1\",\"target\":\"two\","
                     "\"slots\":[[\"a\",0],[\"b\",1]],"
                     "\"status\":\"Ok\",\"starts\":%u,\"executed\":[],\"hit\":[],\"steps\":["
                     "{\"slot\":0,\"status\":\"Ok\",\"starts\":%u,\"decision\":null},"
                     "{\"slot\":1,\"status\":\"Ok\",\"starts\":%u,\"decision\":null}]}\n",
                     c->total, c->starts[0], c->starts[1]);
    rule_make(&b, &e, LINKS_NEW);
    for (i = 0; i < ACTIONS; ++i)
        rule_statement[RULE_DECISIONS + 8*i] = c->decision[i];
    reply.p = (unsigned char *)text;
    reply.n = (size_t)n;
    return (starts_fault(&b, &reply) == NULL) == c->good;
}

static int starts_control(void)
{
    unsigned i;
    int ok = 1;
    for (i = 0; i < COUNT(starts_cases); ++i) {
        if (!starts_case_good(starts_cases + i)) {
            printf("SETUP starts: the rule has a wrong result for case %u\n", i);
            ok = 0;
        }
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
    int entries = entries_control(), change = change_control();
    int replies = replies_control(), records = records_control();
    return tags && starts && statement && entries && change && replies && records;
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
    return found;
}

/* The names on the command line, each one the complete name of a row. */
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

static int rows_run(char **names, int count)
{
    unsigned i, ran = 0, failed = 0, first = count ? 0 : COUNT(usages);
    for (i = 0; i < first; ++i)
        failed += result_print(usages[i].name, usage_check(usages + i));
    for (i = 0; i < COUNT(rows); ++i) {
        if (row_chosen(rows[i].name, names, count)) {
            failed += result_print(rows[i].name, row_run(rows + i));
            ++ran;
        }
    }
    lists_print();
    if (count)
        printf("partial: %u of %u rows\n", ran, (unsigned)COUNT(rows));
    printf("s12 session: %u checks, %u failed, %u need a real proof or a fault\n",
           first + ran, failed, (unsigned)COUNT(needs_real));
    return failed ? 1 : 0;
}

int main(int argc, char **argv)
{
    int result = 2;
    if (argc < 2) {
        fputs("usage: s12-session-test BUILD [ROW ...]\n", stderr);
        return 2;
    }
    if (!geteuid()) {
        puts("SETUP: a mode has no effect for root\nno case ran");
        return 2;
    }
    if (names_good() && chosen_good(argv + 2, argc - 2) && world_make(argv[1]) && control_run()
        && rules_good())
        result = rows_run(argv + 2, argc - 2);
    else
        printf("SETUP control: %s\nno case ran\n", fault);
    world_remove();
    return result;
}
