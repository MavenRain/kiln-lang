/* Exported build files in their real build tools, against the native runner.
   Usage: real LANGC NINJA GMAKE MAKE NIX_BUILD NEW_FOLDER. All paths are
   absolute, and the path of this program is absolute too. A `-` in the place of
   a build tool leaves out its checks. The checks of the compile database use no
   build tool, thus they always run. With four `-`, only these checks run.
   NEW_FOLDER must not exist. The test makes it and leaves its files there. Nix
   keeps files in its store too.

   Each scenario has a new pair of equal trees for each row of r_formats. The
   native tree is for `langc --root TREE build FILE TARGET`. The other tree is
   for the build tool, which starts in it and reads the exported file.

   This program is also the tool of the plans (t_main). The first argument of
   an action selects what it does. An output has these data, each with its
   length: the output path, the working folder relative to the stage, all
   arguments, the complete environment, the size of stdin and all bytes of each
   input. docs/EXPORT.md says that the stage path and argv[0] are different.
   Thus an output does not have these two values.

   Starts: at each start, the tool adds its name to the file TREE.starts next to
   the tree. This side effect shows which actions start. A tool that cannot make
   this record fails. Before each run the test removes this file.

   Nix is different. It starts the tool as a different user and in a folder that
   has no tree, thus the tool makes no record there (t_stored). The starts come
   from the lines of nix-build on stderr (r_built), and the outputs from the
   store paths on its stdout (r_where). No check uses the text of Ninja or Make.

   The compile database is not a build. The test reads its entries (j_base) and
   starts each command itself in the tree (r_compile). The tool then has no
   stage (t_compile). There is no native run to compare.

   Hand-written values: the exit codes, the starts, the set of output files, the
   names and the order of the store paths, the outputs that an edit changes, the
   first part of one output (r_marks), and the entries and outputs of the compile
   database (r_objects). The bytes of all other outputs are only compared between
   the two trees. */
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
#include <utime.h>

#include "../../src/sha3.h"

/* The store of Nix. A different value is only for a check of this program with
   a small program in the place of nix-build. */
#ifndef R_STORE
#define R_STORE "/nix/store/"
#endif

#define R_COUNT(a) (sizeof(a) / sizeof((a)[0]))

enum { R_PATH = 1200, R_LINE = 1024, R_NAME = 160, R_NAMES = 64, R_WORDS = 16 };
enum { R_BYTES = 1 << 17, R_IMAGE = 1 << 22, R_SHOWN = 400, R_SLOTS = 5 };
/* The hash in a store path, and the new bytes of the tool (r_setup). */
enum { R_HASH = 32, R_SALT = 16 };
/* Four actions of 60 s are less than the limit of one program. */
enum { R_SECONDS = 300, R_LATE = 7, R_FAILS = -1000 };
enum { R_NATIVE, R_OTHER, R_SIDES };
/* The runs of one tree: the first run, the run after an edit, no change. */
enum { R_FIRST, R_EDIT, R_IDLE };
enum { R_SEED, R_TEXT };
/* What starts a later action after an edit.
   R_CUTOFF: new bytes of an input. This is the native runner too.
   R_TIMES: a new file time. An output with equal bytes stops nothing, and the
   export refuses an action with two outputs.
   R_NIX: a new store path. An output with equal bytes stops nothing. The
   outputs are in the store and not in the tree. */
enum { R_CUTOFF, R_TIMES, R_NIX, R_KINDS };

typedef struct { int ok; size_t n; char data[R_BYTES]; } RBlob;
typedef struct { int status; RBlob out, err; } RReply;
typedef struct { size_t n; char path[R_NAMES][R_NAME]; } RNames;

/* One build tool. option + 2 is the name of the format. args are the words
   after the program. The command line has one program for each row, in the
   order of the rows. */
typedef struct {
    const char *name, *option, *file;
    const char *args[R_WORDS];
    int kind;
} RFormat;

static const RFormat r_formats[] = {
    { "ninja", "--ninja", "build.ninja", { "-f", "build.ninja", NULL }, R_CUTOFF },
    { "gmake", "--make", "build.mk", { "-r", "-f", "build.mk", NULL }, R_TIMES },
    { "make", "--make", "build.mk", { "-r", "-f", "build.mk", NULL }, R_TIMES },
    { "nix", "--nix", "build.nix",
      { "build.nix", "-A", "all", "--no-out-link", "--max-jobs", "1", "--cores", "1",
        "--option", "substitute", "false", NULL },
      R_NIX },
};
enum { R_FORMATS = sizeof(r_formats) / sizeof(r_formats[0]) };

/* This format has no build tool, thus it is not a row above and the command
   line has no program for it. */
static const RFormat r_compdb = {
    "compdb", "--compdb", "compile_commands.json", { NULL }, R_CUTOFF
};

/* The starts of an action in the first run and in the run after the edit. edit
   has one column for each kind: R_CUTOFF, R_TIMES, R_NIX. drv is the name of
   the action in an export. Actions have the names a0, a1 and so on in rank
   order, then in slot order. */
typedef struct { const char *name, *drv; unsigned first, edit[R_KINDS]; } RAction;
/* store is the name of the store path of this output: the action, then the
   position of the output in the plan. edit: the edit changes the bytes of this
   output. */
typedef struct { const char *path, *store; int edit; } ROutput;

/* The arrays end with an entry that has no name. The outputs are in the order
   of strcmp. source is the file of the edit. refused is the number of the
   action that the export for R_TIMES refuses, or -1. all has the names of the
   store paths in the order of `ALL` in the contract. marks is the first part of
   outputs[0], or NULL. */
typedef struct {
    const char *name, *target, *plan;
    int source, refused;
    RAction actions[R_SLOTS];
    ROutput outputs[R_SLOTS];
    const char *all, *marks;
} RGood;

/* The first action fails. reason is in the native reply, and nix is in the
   stderr of nix-build. The number in nix is the exit code of the command: that
   of the tool, or 1 from `test -f` for an absent output. wrote: the tool made
   its output in the stage before it failed. */
typedef struct {
    const char *name, *target, *plan, *reason, *nix;
    int wrote;
    RAction actions[R_SLOTS];
} RBad;

/* One entry of the compile database, as j_entry reads it. words ends with
   NULL. */
typedef struct {
    const char *directory, *file, *output;
    const char *words[R_WORDS + 1];
} REntry;

/* What one entry must have and must make. text is the content of source. bytes
   is the complete output of t_compile, thus it has each argument. */
typedef struct { const char *source, *text, *output, *bytes; } RObject;

/* Each plan is r_head[0], the digest of the tool, r_head[1] and its own text. */
static const char *const r_head[] = {
    "def src : Root := sourceRoot \"src\"\n"
    "def out : Root := outputRoot \"obj\"\n"
    "def libRoot : Root := outputRoot \"lib\"\n"
    "def seed : Loc src := loc src \"seed.bin\"\n"
    "def text : Loc src := loc src \"text.txt\"\n"
    "def x : Loc out := loc out \"a.o\"\n"
    "def y : Loc out := loc out \"b.o\"\n"
    "def z : Loc out := loc out \"c.o\"\n"
    "def bin : Loc out := loc out \"app\"\n"
    "def infoD : Loc libRoot := loc libRoot \"deep/info.d\"\n"
    "def h : Digest := digest \"",
    "\"\n"
    "tool cc : Tool := program \"/tools/cc\" h true\n"
    "def opts : Settings := settings (loc out \"work\") (limits 60 4096 4096) "
    "(cons (binding \"LANG\" \"C\") nil)\n"
    "def marked : Settings := settings (loc libRoot \"work/main\") (limits 60 4096 4096) "
    "(cons (binding \"LC_ALL\" \"C\") (cons (binding \"TEXT\" "
    "\" $$ ${cmd} #:%'\\\"\\\\ \") nil))\n"
};

static const char r_chain[] =
    "def words : Cmd := command cc marked (cons (literal \"tool-all\") "
    "(cons (literal \"first\") (cons (literal \"\") (cons (literal \"a b\") "
    "(cons (literal \"it's\") (cons (literal \"say \\\"hi\\\"\") "
    "(cons (literal \"$HOME $$\") (cons (literal \"#x\") (cons (literal \":\") "
    "(cons (literal \"%d\") (cons (literal \"a\\\\b\") (cons (literal \"`id` & ;\") "
    "(cons (readArg seed) (cons (writeArg x) nil))))))))))))))\n"
    "rule chainA : Rule := action words (cons (output x) nil)\n"
    "rule chainB : Rule := action (command cc opts (cons (literal \"tool-all\") "
    "(cons (literal \"next\") (cons (readArg x) (cons (writeArg y) nil))))) "
    "(cons (output y) nil)\n"
    "target chainAll : Graph 2 2 := graph 2 (cons chainB (cons chainA nil))\n";

/* The working folder of this action has five components, thus five `../`. */
static const char r_marks[] =
    "file 33:../../../../../out/output/obj/a.o\n"
    "cwd 23:wd/output/lib/work/main\n"
    "arg 8:tool-all\n"
    "arg 5:first\n"
    "arg 0:\n"
    "arg 3:a b\n"
    "arg 4:it's\n"
    "arg 8:say \"hi\"\n"
    "arg 8:$HOME $$\n"
    "arg 2:#x\n"
    "arg 1::\n"
    "arg 2:%d\n"
    "arg 3:a\\b\n"
    "arg 8:`id` & ;\n"
    "arg 37:../../../../../in/source/src/seed.bin\n"
    "arg 33:../../../../../out/output/obj/a.o\n"
    "env 8:LC_ALL=C\n"
    "env 23:TEXT= $$ ${cmd} #:%'\"\\ \n"
    "stdin 0\n"
    "input 256:";

/* The two arms use a.o. The arm c reads it two times. */
static const char r_diamond[] =
    "rule diaA : Rule := action (command cc opts (cons (literal \"tool-all\") "
    "(cons (literal \"a\") (cons (readArg seed) (cons (writeArg x) nil))))) "
    "(cons (output x) nil)\n"
    "rule diaB : Rule := action (command cc opts (cons (literal \"tool-all\") "
    "(cons (literal \"b\") (cons (readArg x) (cons (readArg text) "
    "(cons (writeArg y) nil)))))) (cons (output y) nil)\n"
    "rule diaC : Rule := action (command cc opts (cons (literal \"tool-all\") "
    "(cons (literal \"c\") (cons (readArg x) (cons (readArg x) "
    "(cons (writeArg z) nil)))))) (cons (output z) nil)\n"
    "rule diaD : Rule := action (command cc opts (cons (literal \"tool-all\") "
    "(cons (literal \"d\") (cons (readArg y) (cons (readArg z) "
    "(cons (writeArg bin) nil)))))) (cons (output bin) nil)\n"
    "target diamondAll : Graph 4 2 := graph 2 "
    "(cons diaD (cons diaC (cons diaB (cons diaA nil))))\n";

/* The order of the two arguments is not that of the two outputs. */
static const char r_many[] =
    "rule manyA : Rule := action (command cc opts (cons (literal \"tool-all\") "
    "(cons (literal \"two\") (cons (readArg seed) (cons (writeArg infoD) "
    "(cons (writeArg x) nil)))))) (cons (output x) (cons (output infoD) nil))\n"
    "rule manyB : Rule := action (command cc opts (cons (literal \"tool-all\") "
    "(cons (literal \"use\") (cons (readArg infoD) (cons (writeArg bin) nil))))) "
    "(cons (output bin) nil)\n"
    "target manyAll : Graph 2 1 := graph 1 (cons manyB (cons manyA nil))\n";

static const char r_cutoff[] =
    "rule cutA : Rule := action (command cc opts (cons (literal \"tool-head\") "
    "(cons (literal \"head\") (cons (readArg text) (cons (writeArg x) nil))))) "
    "(cons (output x) nil)\n"
    "rule cutB : Rule := action (command cc opts (cons (literal \"tool-all\") "
    "(cons (literal \"tail\") (cons (readArg x) (cons (writeArg y) nil))))) "
    "(cons (output y) nil)\n"
    "target cutoffAll : Graph 2 1 := graph 1 (cons cutB (cons cutA nil))\n";

static const char r_late[] =
    "rule lateA : Rule := action (command cc opts (cons (literal \"tool-late\") "
    "(cons (literal \"late\") (cons (readArg seed) (cons (writeArg x) nil))))) "
    "(cons (output x) nil)\n"
    "rule lateB : Rule := action (command cc opts (cons (literal \"tool-all\") "
    "(cons (literal \"after\") (cons (readArg x) (cons (writeArg y) nil))))) "
    "(cons (output y) nil)\n"
    "target lateAll : Graph 2 1 := graph 1 (cons lateB (cons lateA nil))\n";

static const char r_none[] =
    "rule noneA : Rule := action (command cc opts (cons (literal \"tool-none\") "
    "(cons (literal \"none\") (cons (readArg seed) (cons (writeArg x) nil))))) "
    "(cons (output x) nil)\n"
    "rule noneB : Rule := action (command cc opts (cons (literal \"tool-all\") "
    "(cons (literal \"after\") (cons (readArg x) (cons (writeArg y) nil))))) "
    "(cons (output y) nil)\n"
    "target noneAll : Graph 2 1 := graph 1 (cons noneB (cons noneA nil))\n";

/* No action uses an output of the other one, and each action fails. Thus only
   the policy of the tool can stop the second start. */
static const char r_halt[] =
    "rule haltA : Rule := action (command cc opts (cons (literal \"tool-late\") "
    "(cons (literal \"halt-a\") (cons (readArg seed) (cons (writeArg x) nil))))) "
    "(cons (output x) nil)\n"
    "rule haltB : Rule := action (command cc opts (cons (literal \"tool-late\") "
    "(cons (literal \"halt-b\") (cons (readArg text) (cons (writeArg y) nil))))) "
    "(cons (output y) nil)\n"
    "target haltAll : Graph 2 1 := graph 1 (cons haltB (cons haltA nil))\n";

/* Two compile actions. The link action has no `-c`, thus the compile database
   does not list it. A read argument that does not end in `.c` changes nothing. */
static const char r_units[] =
    "def mainC : Loc src := loc src \"main.c\"\n"
    "def moreC : Loc src := loc src \"deep/more.c\"\n"
    "rule unitA : Rule := action (command cc opts (cons (literal \"tool-compile\") "
    "(cons (literal \"main\") (cons (literal \"-include\") (cons (readArg text) "
    "(cons (literal \"-D\") (cons (literal \"TEXT=\\\"a\\\\b\\\" $$ 'c'\") "
    "(cons (literal \"-c\") (cons (readArg mainC) (cons (literal \"-o\") "
    "(cons (writeArg x) nil))))))))))) (cons (output x) nil)\n"
    "rule unitB : Rule := action (command cc marked (cons (literal \"tool-compile\") "
    "(cons (literal \"more\") (cons (literal \"-c\") (cons (readArg moreC) "
    "(cons (literal \"-o\") (cons (writeArg infoD) nil))))))) (cons (output infoD) nil)\n"
    "rule unitLink : Rule := action (command cc opts (cons (literal \"tool-all\") "
    "(cons (literal \"link\") (cons (readArg x) (cons (readArg infoD) "
    "(cons (writeArg bin) nil)))))) (cons (output bin) nil)\n"
    "target unitsAll : Graph 3 2 := graph 2 (cons unitLink (cons unitA (cons unitB nil)))\n";

/* The entries in export order. The two actions have the same rank, thus this is
   the slot order. */
static const RObject r_objects[] = {
    { "source/src/main.c", "int first;\n", "output/obj/a.o",
      "arg 12:tool-compile\n"
      "arg 4:main\n"
      "arg 8:-include\n"
      "arg 19:source/src/text.txt\n"
      "arg 2:-D\n"
      "arg 17:TEXT=\"a\\b\" $$ 'c'\n"
      "arg 2:-c\n"
      "arg 17:source/src/main.c\n"
      "arg 2:-o\n"
      "arg 14:output/obj/a.o\n"
      "input 11:int first;\n\n" },
    { "source/src/deep/more.c", "int second;\n", "output/lib/deep/info.d",
      "arg 12:tool-compile\n"
      "arg 4:more\n"
      "arg 2:-c\n"
      "arg 22:source/src/deep/more.c\n"
      "arg 2:-o\n"
      "arg 22:output/lib/deep/info.d\n"
      "input 12:int second;\n\n" },
};

static const RGood r_goods[] = {
    { "chain", "chainAll", r_chain, R_SEED, -1,
      { { "first", "a0", 1, { 1, 1, 1 } }, { "next", "a1", 1, { 1, 1, 1 } },
        { NULL, NULL, 0, { 0, 0, 0 } } },
      { { "output/obj/a.o", "a0-o0", 1 }, { "output/obj/b.o", "a1-o0", 1 },
        { NULL, NULL, 0 } },
      "a0-o0 a1-o0 ", r_marks },
    /* Slot order: d, c, b, a. Thus c is before b in the same rank. */
    { "diamond", "diamondAll", r_diamond, R_TEXT, -1,
      { { "a", "a0", 1, { 0, 0, 0 } }, { "b", "a2", 1, { 1, 1, 1 } },
        { "c", "a1", 1, { 0, 0, 0 } }, { "d", "a3", 1, { 1, 1, 1 } },
        { NULL, NULL, 0, { 0, 0, 0 } } },
      { { "output/obj/a.o", "a0-o0", 0 }, { "output/obj/app", "a3-o0", 1 },
        { "output/obj/b.o", "a2-o0", 1 }, { "output/obj/c.o", "a1-o0", 0 },
        { NULL, NULL, 0 } },
      "a0-o0 a1-o0 a2-o0 a3-o0 ", NULL },
    { "many", "manyAll", r_many, R_SEED, 0,
      { { "two", "a0", 1, { 1, 1, 1 } }, { "use", "a1", 1, { 1, 1, 1 } },
        { NULL, NULL, 0, { 0, 0, 0 } } },
      { { "output/lib/deep/info.d", "a0-o1", 1 }, { "output/obj/a.o", "a0-o0", 1 },
        { "output/obj/app", "a1-o0", 1 }, { NULL, NULL, 0 } },
      "a0-o0 a0-o1 a1-o0 ", NULL },
    /* The edit is after the first line, and `head` uses only that line. */
    { "cutoff", "cutoffAll", r_cutoff, R_TEXT, -1,
      { { "head", "a0", 1, { 1, 1, 1 } }, { "tail", "a1", 1, { 0, 1, 1 } },
        { NULL, NULL, 0, { 0, 0, 0 } } },
      { { "output/obj/a.o", "a0-o0", 0 }, { "output/obj/b.o", "a1-o0", 0 },
        { NULL, NULL, 0 } },
      "a0-o0 a1-o0 ", NULL },
};

static const RBad r_bads[] = {
    { "late", "lateAll", r_late, "{\"Exit\":[7,\"\",\"", "failed with exit code 7", 1,
      { { "late", "a0", 1, { 0, 0, 0 } }, { "after", "a1", 0, { 0, 0, 0 } },
        { NULL, NULL, 0, { 0, 0, 0 } } } },
    { "none", "noneAll", r_none, "\"MISSING_OUTPUT\"", "failed with exit code 1", 0,
      { { "none", "a0", 1, { 0, 0, 0 } }, { "after", "a1", 0, { 0, 0, 0 } },
        { NULL, NULL, 0, { 0, 0, 0 } } } },
};

/* The pair of trees of the current scenario. */
static struct {
    char plan[R_PATH];
    char root[R_SIDES][R_PATH], file[R_SIDES][R_PATH], starts[R_SIDES][R_PATH];
    const char *target;
} r_pair;

static unsigned r_checks, r_failed;
static const char *r_langc, *r_home, *r_scene, *r_program;
static const RFormat *r_form;
static char r_out[R_PATH], r_err[R_PATH], r_digest[65];
static unsigned char r_image[R_IMAGE];
static size_t r_size;
static RReply r_reply[R_SIDES];
static RBlob r_now[R_SIDES], r_first[R_SIDES][R_SLOTS], r_input, r_log, r_kept;

/* A fault of the test itself, not a check. */
static void r_need(int ok, const char *what)
{
    if (!ok) {
        fflush(stdout);
        fprintf(stderr, "real: cannot continue: %s: %s\n", what, strerror(errno));
        exit(2);
    }
}

static void r_path(char *path, const char *a, const char *b, const char *c)
{
    int n = snprintf(path, R_PATH, "%s%s%s", a, b, c);
    r_need(n > 0 && n < R_PATH, "path length");
}

/* ok is 0 if the file is absent or too large. */
static void r_load(const char *path, RBlob *b)
{
    FILE *f = fopen(path, "rb");
    b->ok = 0;
    b->n = 0;
    if (f) {
        b->n = fread(b->data, 1, R_BYTES - 1, f);
        b->ok = !ferror(f) && fgetc(f) == EOF;
        fclose(f);
    }
    b->data[b->n] = 0;
}

/* The tool. */

static const char *t_last(const char *text, const char *part)
{
    const char *found = NULL, *p;
    for (p = strstr(text, part); p; p = strstr(p + 1, part))
        found = p;
    return found;
}

/* The path of a staged file is `../` one or more times, then `in/F` or
   `out/F`. */
static int t_role(const char *arg, const char *role)
{
    const char *p = arg;
    while (!strncmp(p, "../", 3))
        p += 3;
    return p != arg && !strncmp(p, role, strlen(role));
}

/* The stage is output/.kiln/work.N or .kiln-export/aN in the tree. */
static int t_start(const char *cwd, const char *name)
{
    char path[R_PATH], line[R_NAME];
    const char *end = t_last(cwd, "/output/.kiln/");
    int fd, n, ok;
    if (!end)
        end = t_last(cwd, "/.kiln-export/");
    if (!end)
        return 0;
    n = snprintf(path, sizeof(path), "%.*s.starts", (int)(end - cwd), cwd);
    if (n < 0 || n >= (int)sizeof(path))
        return 0;
    n = snprintf(line, sizeof(line), "%s\n", name);
    if (n < 0 || n >= (int)sizeof(line))
        return 0;
    fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (fd < 0)
        return 0;
    ok = write(fd, line, (size_t)n) == n;
    return !close(fd) && ok;
}

/* Only Nix starts the tool with a path in its store. */
static int t_stored(const char *program)
{
    return !strncmp(program, R_STORE, sizeof(R_STORE) - 1);
}

static int t_item(FILE *out, const char *kind, const char *data, size_t n)
{
    return fprintf(out, "%s %lu:", kind, (unsigned long)n) > 0 &&
           fwrite(data, 1, n, out) == n && fputc('\n', out) != EOF;
}

/* O_EXCL: a new stage has no old output. head: use only the first line of each
   input. */
static int t_write(const char *path, int argc, char **argv, const char *wd, long rest, int head)
{
    extern char **environ;
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600), i, ok;
    FILE *out = fd < 0 ? NULL : fdopen(fd, "wb");
    const char *end;
    if (!out)
        return 0;
    ok = t_item(out, "file", path, strlen(path)) && t_item(out, "cwd", wd, strlen(wd));
    for (i = 1; i < argc; ++i)
        ok = ok && t_item(out, "arg", argv[i], strlen(argv[i]));
    for (i = 0; environ[i]; ++i)
        ok = ok && t_item(out, "env", environ[i], strlen(environ[i]));
    ok = ok && fprintf(out, "stdin %ld\n", rest) > 0;
    for (i = 3; i < argc; ++i) {
        if (!t_role(argv[i], "in/"))
            continue;
        r_load(argv[i], &r_input);
        end = head ? memchr(r_input.data, '\n', r_input.n) : NULL;
        ok = ok && r_input.ok &&
             t_item(out, "input", r_input.data,
                    end ? (size_t)(end - r_input.data) + 1 : r_input.n);
    }
    return !fclose(out) && ok;
}

/* A command of the compile database. The test starts it at the top of the tree,
   thus there is no stage, no `../` and no record of the start. The word after
   `-c` is the input, and the word after `-o` is the output. O_EXCL: an output
   that is there before the start is a failure. */
static int t_compile(int argc, char **argv)
{
    const char *from = NULL, *to = NULL;
    FILE *out;
    int fd, i, ok;
    for (i = 2; i < argc; ++i) {
        from = strcmp(argv[i - 1], "-c") ? from : argv[i];
        to = strcmp(argv[i - 1], "-o") ? to : argv[i];
    }
    if (!from || !to)
        return 13;
    r_load(from, &r_input);
    fd = open(to, O_WRONLY | O_CREAT | O_EXCL, 0600);
    out = fd < 0 ? NULL : fdopen(fd, "wb");
    if (!out)
        return 12;
    ok = r_input.ok;
    for (i = 1; i < argc; ++i)
        ok = ok && t_item(out, "arg", argv[i], strlen(argv[i]));
    ok = ok && t_item(out, "input", r_input.data, r_input.n);
    return !fclose(out) && ok ? 0 : 12;
}

/* Arguments: the mode, the name of the action, then words and files.
   tool-compile is for the compile database only: see t_compile.
   tool-all   uses each byte of the inputs.
   tool-head  uses the first line of each input.
   tool-late  makes its outputs as tool-all does, then exits R_LATE.
   tool-none  makes no output and exits 0. */
static int t_main(int argc, char **argv)
{
    static char cwd[R_PATH], bytes[4096];
    static const struct utimbuf fixed = { 946684800, 946684800 };
    const char *wd;
    long rest;
    int i, made = 0;
    if (argc < 3 || !getcwd(cwd, sizeof(cwd)))
        return 10;
    if (!strcmp(argv[1], "tool-compile"))
        return t_compile(argc, argv);
    wd = t_last(cwd, "/wd/");
    if (!wd || (!t_stored(argv[0]) && !t_start(cwd, argv[2])))
        return 11;
    rest = (long)read(0, bytes, sizeof(bytes));
    if (!strcmp(argv[1], "tool-none"))
        return 0;
    for (i = 3; i < argc; ++i) {
        if (!t_role(argv[i], "out/"))
            continue;
        if (!t_write(argv[i], argc, argv, wd + 1, rest, !strcmp(argv[1], "tool-head")))
            return 12;
        /* The chain producer gives changed bytes the same reproducible time.
           Its consumer must still run on the edit and stay idle after it. */
        if (!strcmp(argv[2], "first") && utime(argv[i], &fixed))
            return 12;
        ++made;
    }
    if (!made)
        return 13;
    return strcmp(argv[1], "tool-late") ? 0 : R_LATE;
}

/* Checks. A check that fails prints the scenario, the format and the values. */

static const char *r_side(int side)
{
    return side == R_NATIVE ? "native" : r_form->name;
}

/* The outputs and the starts of this side come from Nix. */
static int r_stored(int side)
{
    return side == R_OTHER && r_form->kind == R_NIX;
}

static int r_check(int ok, const char *step, const char *side, const char *part)
{
    ++r_checks;
    if (!ok) {
        ++r_failed;
        printf("FAIL %s (%s), %s, %s: %s\n", r_scene, r_form->option + 2, step, side, part);
    }
    return ok;
}

static void r_show(const char *label, const char *data, size_t n)
{
    size_t i;
    printf("  %s: ", label);
    for (i = 0; i < n && i < R_SHOWN; ++i) {
        unsigned char c = (unsigned char)data[i];
        if (c >= 0x20 && c < 0x7f)
            putchar(c);
        else
            printf("\\x%02x", c);
    }
    puts(i < n ? " ..." : "");
}

static void r_streams(int side)
{
    const RReply *r = &r_reply[side];
    printf("  exit code: %d\n", r->status);
    r_show("stdout", r->out.data, r->out.n);
    r_show("stderr", r->err.data, r->err.n);
}

static void r_texts(const char *step, int side, const char *part, const char *got,
                    const char *want)
{
    if (!r_check(!strcmp(got, want), step, r_side(side), part)) {
        r_show("found", got, strlen(got));
        r_show("expected", want, strlen(want));
    }
}

static int r_equal(const RBlob *a, const RBlob *b)
{
    return a->ok && b->ok && a->n == b->n && !memcmp(a->data, b->data, a->n);
}

/* Show each blob from a point just before the first byte that is different. */
static void r_differ(const char *left, const RBlob *a, const char *right, const RBlob *b)
{
    size_t i = 0, from;
    while (i < a->n && i < b->n && a->data[i] == b->data[i])
        ++i;
    from = i > 40 ? i - 40 : 0;
    printf("  first difference: byte %lu; sizes %lu and %lu%s\n", (unsigned long)i,
           (unsigned long)a->n, (unsigned long)b->n,
           a->ok && b->ok ? "" : "; a file is absent or too large");
    r_show(left, a->data + from, a->n - from);
    r_show(right, b->data + from, b->n - from);
}

static void r_hash(const RBlob *b, char hex[65])
{
    if (b->ok)
        sha3_256(hex, b->data, b->n);
    else
        strcpy(hex, "absent");
}

/* Processes. */

/* The two last names must not come into an action. A `cd` that uses CDPATH
   goes to a wrong folder. */
static void r_child(const char *dir, char **argv)
{
    static char *const env[] = {
        "PATH=/usr/bin:/bin", "CDPATH=/", "KILN_HOST_ONLY=leak", NULL
    };
    int in = open("/dev/null", O_RDONLY | O_CLOEXEC);
    int out = open(r_out, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    int err = open(r_err, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (in >= 0 && out >= 0 && err >= 0 && dup2(in, 0) == 0 && dup2(out, 1) == 1 &&
        dup2(err, 2) == 2 && !chdir(dir)) {
        signal(SIGALRM, SIG_DFL);
        alarm(R_SECONDS);
        execve(argv[0], argv, env);
    }
    _exit(127);
}

/* status is the exit code, or the signal number with a minus sign. */
static void r_run(const char *dir, const char *const *words, int side)
{
    RReply *r = &r_reply[side];
    char *argv[R_WORDS + 1];
    int i, status = 0;
    pid_t pid, got;
    for (i = 0; words[i]; ++i) {
        r_need(i < R_WORDS, "space for words");
        argv[i] = (char *)words[i];
    }
    argv[i] = NULL;
    fflush(stdout);
    pid = fork();
    r_need(pid >= 0, "fork");
    if (!pid)
        r_child(dir, argv);
    do
        got = waitpid(pid, &status, 0);
    while (got < 0 && errno == EINTR);
    r_need(got == pid, "waitpid");
    r->status = WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status);
    r_load(r_out, &r->out);
    r_load(r_err, &r->err);
}

/* Build one of the trees. */
static void r_build(int side)
{
    const char *native[] = {
        r_langc, "--root", r_pair.root[R_NATIVE], "build", r_pair.plan, r_pair.target, NULL
    };
    const char *other[R_WORDS];
    int i = 0;
    r_need(!unlink(r_pair.starts[side]) || errno == ENOENT, r_pair.starts[side]);
    if (side == R_NATIVE) {
        r_run(r_home, native, side);
        return;
    }
    other[0] = r_program;
    do {
        r_need(i + 1 < R_WORDS, "space for words");
        other[i + 1] = r_form->args[i];
    } while (r_form->args[i++]);
    r_run(r_pair.root[side], other, side);
}

/* R_FAILS: each exit code from 1 to 126. The contract gives no number for a
   build tool. 127 is a program that did not start. */
static void r_code(const char *step, int side, int want)
{
    int got = r_reply[side].status;
    int ok = want == R_FAILS ? got > 0 && got < 127 : got == want;
    char part[64];
    if (want == R_FAILS)
        snprintf(part, sizeof(part), "exit code %d, not 1 to 126", got);
    else
        snprintf(part, sizeof(part), "exit code %d, not %d", got, want);
    if (!r_check(ok, step, r_side(side), part))
        r_streams(side);
}

static void r_says(const char *step, const char *want)
{
    if (!r_check(strstr(r_reply[R_NATIVE].out.data, want) != NULL, step, "native",
                 "part of the reply")) {
        r_show("expected", want, strlen(want));
        r_streams(R_NATIVE);
    }
}

/* Nix gives the exit code of the command that failed. A digit after want is a
   different exit code. */
static void r_tells(const char *step, const char *want)
{
    const char *p = strstr(r_reply[R_OTHER].err.data, want);
    char next = p ? p[strlen(want)] : '0';
    if (!r_check(next < '0' || next > '9', step, r_side(R_OTHER), "reason on stderr")) {
        r_show("expected", want, strlen(want));
        r_streams(R_OTHER);
    }
}

/* Files and trees. */

static void r_put(const char *path, const void *data, size_t n, mode_t mode)
{
    FILE *f = fopen(path, "wb");
    r_need(f != NULL, path);
    r_need(fwrite(data, 1, n, f) == n, path);
    r_need(!fclose(f) && !chmod(path, mode), path);
}

/* Write one source in the two trees. An edit changes one byte of the seed. In
   the text it changes the second line only. */
static void r_source(int which, int edited)
{
    static const char *const names[] = { "/source/src/seed.bin", "/source/src/text.txt" };
    static const char *const text[] = { "line one\nline two\n", "line one\nline 2\n" };
    char seed[256], path[R_PATH];
    int i, side;
    for (i = 0; i < 256; ++i)
        seed[i] = (char)i;
    if (edited)
        seed[200] = 'Z';
    for (side = 0; side < R_SIDES; ++side) {
        r_path(path, r_pair.root[side], names[which], "");
        if (which == R_SEED)
            r_put(path, seed, sizeof(seed), 0600);
        else
            r_put(path, text[edited], strlen(text[edited]), 0600);
    }
}

/* Export the plan into one tree. The exit code and the reply must be exact. */
static void r_export(int side, int code, const char *want)
{
    const char *words[] = {
        r_langc, "build", r_pair.plan, r_pair.target, "-o", r_pair.file[side],
        r_form->option, NULL
    };
    r_run(r_home, words, side);
    r_code("export", side, code);
    if (!r_check(!strcmp(r_reply[side].out.data, want) && !r_reply[side].err.n, "export",
                 r_side(side), "reply")) {
        r_show("expected", want, strlen(want));
        r_streams(side);
    }
}

/* Make the plan and the two trees. */
static void r_trees(const char *name, const char *target, const char *plan)
{
    static const char *const dirs[] = {
        "", "/source", "/source/src", "/output", "/bin", "/bin/tools"
    };
    char base[R_PATH], path[R_PATH];
    FILE *f;
    size_t i;
    int side;
    r_scene = name;
    r_pair.target = target;
    r_path(path, r_home, "/", r_form->name);
    r_path(base, path, "-", name);
    r_need(!mkdir(base, 0700), base);
    r_path(r_pair.plan, base, "/plan.kiln", "");
    f = fopen(r_pair.plan, "wb");
    r_need(f != NULL, r_pair.plan);
    r_need(fputs(r_head[0], f) >= 0 && fputs(r_digest, f) >= 0 && fputs(r_head[1], f) >= 0 &&
           fputs(plan, f) >= 0, r_pair.plan);
    r_need(!fclose(f), r_pair.plan);
    for (side = 0; side < R_SIDES; ++side) {
        r_path(r_pair.root[side], base, "/", r_side(side));
        r_path(r_pair.file[side], r_pair.root[side], "/", r_form->file);
        r_path(r_pair.starts[side], r_pair.root[side], ".starts", "");
        for (i = 0; i < R_COUNT(dirs); ++i) {
            r_path(path, r_pair.root[side], dirs[i], "");
            r_need(!mkdir(path, 0700), path);
        }
        r_path(path, r_pair.root[side], "/bin/tools/cc", "");
        r_put(path, r_image, r_size, 0700);
    }
    r_source(R_SEED, 0);
    r_source(R_TEXT, 0);
}

/* Make the plan and the two trees, and export the plan into each tree. */
static void r_open(const char *name, const char *target, const char *plan)
{
    char want[R_LINE];
    int side;
    r_trees(name, target, plan);
    snprintf(want, sizeof(want), "{\"schema\":\"kiln-export-v1\",\"format\":\"%s\"}\n",
             r_form->option + 2);
    for (side = 0; side < R_SIDES; ++side) {
        r_export(side, 0, want);
        r_load(r_pair.file[side], &r_now[side]);
    }
    if (!r_check(r_now[R_NATIVE].n && r_equal(&r_now[R_NATIVE], &r_now[R_OTHER]), "export",
                 "both", "equal bytes of the exported file"))
        r_differ("native", &r_now[R_NATIVE], r_form->name, &r_now[R_OTHER]);
}

/* The count of the lines that are equal to name. NULL: all lines. */
static unsigned r_lines(const RBlob *b, const char *name)
{
    const char *p = b->data, *end;
    unsigned n = 0;
    while ((end = strchr(p, '\n')) != NULL) {
        n += !name || (strlen(name) == (size_t)(end - p) && !strncmp(p, name, strlen(name)));
        p = end + 1;
    }
    return n;
}

static void r_add(char *text, const char *name, unsigned n)
{
    size_t used = strlen(text);
    int more = snprintf(text + used, R_LINE - used, "%s=%u ", name, n);
    r_need(more > 0 && (size_t)more < R_LINE - used, "space for a line");
}

/* The name in a store path, after the hash and one hyphen. *n is its length.
   NULL: the text up to end is not a store path. */
static const char *r_name(const char *path, const char *end, size_t *n)
{
    size_t root = sizeof(R_STORE) - 1, head = root + R_HASH + 1;
    if ((size_t)(end - path) <= head || strncmp(path, R_STORE, root) || path[head - 1] != '-')
        return NULL;
    *n = (size_t)(end - path) - head;
    return path + head;
}

/* Make the text of a starts file from the stderr of nix-build. Nix writes this
   line for each start: building 'STORE_PATH.drv'...
   A line with the same first word and a different form gives the name `?`. */
static void r_built(const RBlob *err, RBlob *log)
{
    static const char head[] = "building '", tail[] = ".drv'...";
    const char *p, *end, *name;
    size_t n = 0, last = sizeof(tail) - 1;
    r_need(err->ok, "stderr of the build tool");
    log->ok = 1;
    log->n = 0;
    for (p = err->data; *p; p = *end ? end + 1 : end) {
        end = p + strcspn(p, "\n");
        if (strncmp(p, head, sizeof(head) - 1))
            continue;
        name = r_name(p + sizeof(head) - 1, end, &n);
        if (name && n > last && !memcmp(name + n - last, tail, last)) {
            n -= last;
        } else {
            name = "?";
            n = 1;
        }
        memcpy(log->data + log->n, name, n);
        log->n += n;
        log->data[log->n++] = '\n';
    }
    log->data[log->n] = 0;
}

static unsigned r_due(const RAction *a, int side, int when)
{
    if (when == R_EDIT)
        return a->edit[side == R_NATIVE ? R_CUTOFF : r_form->kind];
    return when == R_FIRST ? a->first : 0;
}

static unsigned r_sum(const RAction *actions, int side, int when)
{
    unsigned i, sum = 0;
    for (i = 0; actions[i].name; ++i)
        sum += r_due(&actions[i], side, when);
    return sum;
}

/* Put the starts of the last run of this tree into r_log. */
static void r_record(int side)
{
    if (r_stored(side))
        r_built(&r_reply[side].err, &r_log);
    else
        r_load(r_pair.starts[side], &r_log);
}

/* The starts of the last run of this tree, with no order. */
static void r_starts(const char *step, int side, const RAction *actions, int when)
{
    char got[R_LINE] = "", want[R_LINE] = "";
    unsigned i;
    r_record(side);
    for (i = 0; actions[i].name; ++i) {
        r_add(got, actions[i].name,
              r_lines(&r_log, r_stored(side) ? actions[i].drv : actions[i].name));
        r_add(want, actions[i].name, r_due(&actions[i], side, when));
    }
    r_add(got, "all", r_lines(&r_log, NULL));
    r_add(want, "all", r_sum(actions, side, when));
    r_texts(step, side, "starts of the tool", got, want);
}

/* All names below path that are not folders. The state of the native runner is
   not an output. */
static void r_walk(int side, const char *path, RNames *names)
{
    char full[R_PATH], next[R_PATH];
    struct dirent *e;
    struct stat st;
    DIR *d;
    r_path(full, r_pair.root[side], "/", path);
    d = opendir(full);
    r_need(d != NULL, full);
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        r_path(next, path, "/", e->d_name);
        if (side == R_NATIVE && !strcmp(next, "output/.kiln"))
            continue;
        r_path(full, r_pair.root[side], "/", next);
        r_need(!lstat(full, &st), full);
        if (S_ISDIR(st.st_mode)) {
            r_walk(side, next, names);
        } else {
            r_need(names->n < R_NAMES && strlen(next) < R_NAME, "space for names");
            strcpy(names->path[names->n++], next);
        }
    }
    closedir(d);
}

static int r_order(const void *a, const void *b)
{
    return strcmp(a, b);
}

/* The names of the store paths on the stdout of nix-build, in their order. A
   line that is not a store path gives the name `?`. */
static void r_paths(const char *step, const char *want)
{
    char got[R_LINE] = "";
    const char *p, *end, *name;
    size_t n = 0, used = 0;
    for (p = r_reply[R_OTHER].out.data; *p; p = *end ? end + 1 : end) {
        end = p + strcspn(p, "\n");
        name = r_name(p, end, &n);
        if (!name) {
            name = "?";
            n = 1;
        }
        if (used + n + 2 > sizeof(got)) {
            strcpy(got, "too much text");
            break;
        }
        memcpy(got + used, name, n);
        used += n;
        got[used++] = ' ';
        got[used] = 0;
    }
    r_texts(step, R_OTHER, "names of the store paths", got, want);
}

/* The path of one output. For Nix it is the line of stdout with the correct
   name. With no such line the path is empty, and r_load finds no file. */
static void r_where(char *path, int side, const ROutput *o)
{
    const char *p, *end, *name;
    size_t n = 0;
    if (!r_stored(side)) {
        r_path(path, r_pair.root[side], "/", o->path);
        return;
    }
    path[0] = 0;
    for (p = r_reply[side].out.data; *p && !path[0]; p = *end ? end + 1 : end) {
        end = p + strcspn(p, "\n");
        name = r_name(p, end, &n);
        if (name && n == strlen(o->store) && !memcmp(name, o->store, n) && end - p < R_PATH) {
            memcpy(path, p, (size_t)(end - p));
            path[end - p] = 0;
        }
    }
}

/* outputs NULL: there must be no output. Nix never writes one in the tree. */
static void r_set(const char *step, int side, const ROutput *outputs)
{
    static RNames names;
    static char got[R_NAMES * (R_NAME + 1) + 1], want[R_NAMES * (R_NAME + 1) + 1];
    size_t i;
    got[0] = want[0] = 0;
    names.n = 0;
    r_walk(side, "output", &names);
    qsort(names.path, names.n, sizeof(names.path[0]), r_order);
    for (i = 0; i < names.n; ++i) {
        strcat(got, names.path[i]);
        strcat(got, " ");
    }
    for (i = 0; outputs && !r_stored(side) && outputs[i].path; ++i) {
        strcat(want, outputs[i].path);
        strcat(want, " ");
    }
    r_texts(step, side, "set of output files", got, want);
}

/* Compare each output between the trees. The first run keeps the bytes. A run
   after an edit compares them with those of the first run in the same tree. The
   mode of a file is not compared, because Nix changes it in the store. */
static void r_outputs(const char *step, const ROutput *outputs, int when)
{
    char path[R_PATH], hex[R_SIDES][65], old[65], part[R_LINE];
    int i, side, same;
    for (i = 0; outputs[i].path; ++i) {
        for (side = 0; side < R_SIDES; ++side) {
            r_where(path, side, &outputs[i]);
            r_load(path, &r_now[side]);
            r_hash(&r_now[side], hex[side]);
        }
        snprintf(part, sizeof(part), "equal SHA3-256 of %s", outputs[i].path);
        if (!r_check(r_now[R_NATIVE].ok && r_now[R_OTHER].ok &&
                     !strcmp(hex[R_NATIVE], hex[R_OTHER]), step, "both", part))
            printf("  native: %s\n  %s: %s\n", hex[R_NATIVE], r_form->name, hex[R_OTHER]);
        snprintf(part, sizeof(part), "equal bytes of %s", outputs[i].path);
        if (!r_check(r_equal(&r_now[R_NATIVE], &r_now[R_OTHER]), step, "both", part))
            r_differ("native", &r_now[R_NATIVE], r_form->name, &r_now[R_OTHER]);
        for (side = 0; side < R_SIDES; ++side) {
            if (when == R_FIRST) {
                memcpy(&r_first[side][i], &r_now[side], sizeof(r_now[side]));
                continue;
            }
            same = r_equal(&r_now[side], &r_first[side][i]);
            snprintf(part, sizeof(part), "%s bytes of %s as in the first run",
                     outputs[i].edit ? "not the same" : "the same", outputs[i].path);
            if (!r_check(r_now[side].ok && r_first[side][i].ok && same == !outputs[i].edit,
                         step, r_side(side), part)) {
                r_hash(&r_first[side][i], old);
                printf("  first run: %s\n  now: %s\n", old, hex[side]);
            }
        }
    }
}

/* Scenarios. */

static void r_marked(const char *step, const RGood *s)
{
    size_t n = strlen(s->marks);
    int side;
    for (side = 0; side < R_SIDES; ++side) {
        const RBlob *b = &r_first[side][0];
        if (!r_check(b->ok && b->n >= n && !memcmp(b->data, s->marks, n), step, r_side(side),
                     "arguments and environment written by hand")) {
            r_show("found", b->data, b->n);
            r_show("expected", s->marks, n);
        }
    }
}

/* Run the two trees and compare them. */
static void r_both(const char *step, const RGood *s, int when)
{
    char want[64];
    int side;
    snprintf(want, sizeof(want), "\"status\":\"Ok\",\"starts\":%u,",
             r_sum(s->actions, R_NATIVE, when));
    for (side = 0; side < R_SIDES; ++side) {
        r_build(side);
        r_code(step, side, 0);
        if (side == R_NATIVE)
            r_says(step, want);
        r_starts(step, side, s->actions, when);
        r_set(step, side, s->outputs);
        if (r_stored(side)) {
            r_paths(step, s->all);
            memcpy(&r_kept, &r_reply[side].out, sizeof(r_kept));
        }
    }
    r_outputs(step, s->outputs, when);
}

static void r_idle(const char *step, const RGood *s)
{
    r_build(R_OTHER);
    r_code(step, R_OTHER, 0);
    r_starts(step, R_OTHER, s->actions, R_IDLE);
    if (r_stored(R_OTHER) &&
        !r_check(r_equal(&r_kept, &r_reply[R_OTHER].out), step, r_side(R_OTHER),
                 "the store paths of the run before"))
        r_differ("before", &r_kept, "now", &r_reply[R_OTHER].out);
}

/* POSIX make has no rule that makes two outputs in one run. */
static void r_refuse(const RGood *s)
{
    char want[R_LINE];
    struct stat st;
    int side;
    r_trees(s->name, s->target, s->plan);
    snprintf(want, sizeof(want), "{\"schema\":\"kiln-export-v1\",\"error\":\"EXPORT_UNSUPPORTED\","
             "\"format\":\"%s\",\"reason\":\"many-outputs\",\"action\":%d}\n",
             r_form->option + 2, s->refused);
    for (side = 0; side < R_SIDES; ++side) {
        r_export(side, 1, want);
        r_check(lstat(r_pair.file[side], &st) < 0 && errno == ENOENT, "export",
                r_side(side), "no exported file");
    }
}

static void r_good(const RGood *s)
{
    if (r_form->kind == R_TIMES && s->refused >= 0) {
        r_refuse(s);
        return;
    }
    r_open(s->name, s->target, s->plan);
    r_both("first run", s, R_FIRST);
    if (s->marks)
        r_marked("first run", s);
    r_idle("second run, no change", s);
    /* A make that compares whole seconds does not see an earlier edit. */
    if (r_form->kind == R_TIMES)
        sleep(2);
    r_source(s->source, 1);
    r_both("run after the edit", s, R_EDIT);
    r_idle("run after the edit, no change", s);
}

/* The stage stays after the action, thus it shows what the tool made there. The
   stage of Nix is not in the tree, and Nix removes it. For Nix the exit code of
   the tool shows the same: R_LATE comes only after a good write. */
static void r_bad(const RBad *s)
{
    static const char step[] = "run with a failure";
    static const char *const stages[] = {
        "/.kiln-export/a0/out/output/obj/a.o", "/.kiln-export"
    };
    char path[R_PATH];
    struct stat st;
    int side, found, wrote = !r_stored(R_OTHER) && s->wrote;
    r_open(s->name, s->target, s->plan);
    for (side = 0; side < R_SIDES; ++side) {
        r_build(side);
        r_code(step, side, side == R_NATIVE ? 1 : R_FAILS);
        if (side == R_NATIVE)
            r_says(step, s->reason);
        r_starts(step, side, s->actions, R_FIRST);
        r_set(step, side, NULL);
        if (r_stored(side)) {
            r_tells(step, s->nix);
            r_paths(step, "");
        }
    }
    r_path(path, r_pair.root[R_OTHER], stages[r_stored(R_OTHER)], "");
    found = !lstat(path, &st);
    if (!r_check(found == wrote, step, r_side(R_OTHER), "output in the stage"))
        printf("  found: %d\n  expected: %d\n", found, wrote);
}

/* docs/EXPORT.md, `tool option`: the default of each tool is to start no new
   action after a failure. docs/RUN.md: stop is the default of the native runner,
   and with one worker it starts the first key only. Each action of r_halt fails.
   A tool that stops starts one action, and a tool that keeps going starts two.
   This is correct only if the second action cannot start before the first one
   fails. The limit of one action at a time comes from:
     native  the bound 1 of the plan;
     ninja   the pool `kiln` with the depth 1 in the exported file. Without a
             pool, Ninja runs more than one job by default;
     make    no `-j` in r_formats, for the two programs;
     nix     `--max-jobs 1` in r_formats.
   The arguments in r_formats must not have a policy, such as `-k`. The contract
   does not say which action is the first, thus the check adds the two counts. */
static void r_stop(void)
{
    static const char step[] = "run with two independent failures";
    char got[R_LINE], want[R_LINE];
    int side, stored;
    r_open("stop", "haltAll", r_halt);
    for (side = 0; side < R_SIDES; ++side) {
        stored = r_stored(side);
        r_build(side);
        r_code(step, side, side == R_NATIVE ? 1 : R_FAILS);
        if (side == R_NATIVE)
            r_says(step, "{\"Exit\":[7,\"\",\"");
        r_record(side);
        got[0] = want[0] = 0;
        r_add(got, "halt-a or halt-b", r_lines(&r_log, stored ? "a0" : "halt-a") +
                                       r_lines(&r_log, stored ? "a1" : "halt-b"));
        r_add(got, "all", r_lines(&r_log, NULL));
        r_add(want, "halt-a or halt-b", 1);
        r_add(want, "all", 1);
        r_texts(step, side, "starts of the tool", got, want);
        r_set(step, side, NULL);
        if (stored) {
            r_tells(step, "failed with exit code 7");
            r_paths(step, "");
        }
    }
}

/* The reader of the compile database. It accepts only the exact form in
   docs/EXPORT.md: the order of the fields, one line for each entry, and no space
   outside a string. Each action of r_units has one output, thus each entry has
   `output`. p is the next byte, or NULL after the first fault. */

static char *j_text(char *p, const char *want)
{
    size_t n = strlen(want);
    return p && !strncmp(p, want, n) ? p + n : NULL;
}

/* The value replaces the text of the string. A backslash is correct only before
   a quote or a backslash. */
static char *j_string(char *p, const char **value)
{
    char *to;
    p = j_text(p, "\"");
    *value = to = p;
    while (p && *p != '"') {
        if (*p == '\\' && p[1] != '"' && p[1] != '\\')
            return NULL;
        p += *p == '\\';
        if (*p < 0x20 || *p > 0x7e)
            return NULL;
        *to++ = *p++;
    }
    if (!p)
        return NULL;
    *to = 0;
    return p + 1;
}

static char *j_entry(char *p, REntry *e)
{
    int n = 1;
    p = j_string(j_text(p, "{\"directory\":"), &e->directory);
    p = j_string(j_text(p, ",\"file\":"), &e->file);
    p = j_string(j_text(p, ",\"arguments\":["), &e->words[0]);
    while (p && *p == ',' && n < R_WORDS)
        p = j_string(p + 1, &e->words[n++]);
    e->words[n] = NULL;
    p = j_string(j_text(p, "],\"output\":"), &e->output);
    return j_text(p, "}");
}

/* The count of the entries. 0: the file does not have the exact form, or it has
   no entry or more than R_SLOTS. */
static size_t j_base(RBlob *b, REntry *entries)
{
    char *p = j_text(b->data, "[\n");
    size_t n = 0;
    do {
        p = j_entry(n ? j_text(p, ",\n") : p, &entries[n]);
        ++n;
    } while (p && *p == ',' && n < R_SLOTS);
    p = j_text(p, "\n]\n");
    return b->ok && p == b->data + b->n ? n : 0;
}

/* docs/EXPORT.md, check 3 of the compile database: start each entry one time in
   its `directory`, with exactly its `arguments`. It must exit 0 and make its
   `output`. The tree has `source`, `bin` and the folders of the outputs. No
   command before this one makes an output, and the tool refuses an old one. */
static void r_compile(void)
{
    static const char *const dirs[] = {
        "/source/src/deep", "/output/obj", "/output/lib", "/output/lib/deep"
    };
    static REntry entries[R_SLOTS];
    char path[R_PATH], step[R_NAME];
    const char *root = r_pair.root[R_OTHER];
    size_t i, n;
    r_form = &r_compdb;
    r_open("compile", "unitsAll", r_units);
    for (i = 0; i < R_COUNT(dirs); ++i) {
        r_path(path, root, dirs[i], "");
        r_need(!mkdir(path, 0700), path);
    }
    for (i = 0; i < R_COUNT(r_objects); ++i) {
        r_path(path, root, "/", r_objects[i].source);
        r_put(path, r_objects[i].text, strlen(r_objects[i].text), 0600);
    }
    if (!r_check(j_base(&r_now[R_OTHER], entries) == R_COUNT(r_objects), "export",
                 r_side(R_OTHER), "exact form with two entries")) {
        r_show("found", r_now[R_NATIVE].data, r_now[R_NATIVE].n);
        return;
    }
    for (i = 0; i < R_COUNT(r_objects); ++i) {
        const RObject *o = &r_objects[i];
        const REntry *e = &entries[i];
        snprintf(step, sizeof(step), "start of entry %lu", (unsigned long)i);
        r_texts(step, R_OTHER, "directory", e->directory, ".");
        r_texts(step, R_OTHER, "file", e->file, o->source);
        r_texts(step, R_OTHER, "first argument", e->words[0], "bin/tools/cc");
        r_texts(step, R_OTHER, "output", e->output, o->output);
        r_path(path, root, "/", e->directory);
        r_run(path, e->words, R_OTHER);
        r_code(step, R_OTHER, 0);
        r_path(path, root, "/", e->output);
        r_load(path, &r_input);
        n = strlen(o->bytes);
        if (!r_check(r_input.ok && r_input.n == n && !memcmp(r_input.data, o->bytes, n), step,
                     r_side(R_OTHER), "bytes of the output")) {
            r_show("found", r_input.data, r_input.n);
            r_show("expected", o->bytes, n);
        }
    }
}

/* Nix keeps each result in its store. With equal inputs, a second run of this
   program starts no action, and the checks of the first run fail. Thus the tool
   gets R_SALT new random bytes after its last byte in each run. The tool is an
   input of each action, thus each action is new. An output has no bytes of the
   tool and not its digest, thus the expected bytes stay the same. */
static void r_salt(void)
{
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    r_need(fd >= 0 && r_size + R_SALT < sizeof(r_image) &&
           read(fd, r_image + r_size, R_SALT) == R_SALT && !close(fd), "/dev/urandom");
    r_size += R_SALT;
}

static void r_setup(const char *self)
{
    FILE *f = fopen(self, "rb");
    r_need(f != NULL, self);
    r_size = fread(r_image, 1, sizeof(r_image), f);
    r_need(r_size && r_size < sizeof(r_image) && !ferror(f) && !fclose(f), self);
    r_salt();
    sha3_256(r_digest, r_image, r_size);
    r_need(!mkdir(r_home, 0700), r_home);
    r_path(r_out, r_home, "/stdout", "");
    r_path(r_err, r_home, "/stderr", "");
}

int main(int argc, char **argv)
{
    size_t i, j;
    int k, left, absolute = 1;
    if (argc > 1 && !strncmp(argv[1], "tool-", 5))
        return t_main(argc, argv);
    for (k = 0; k < argc; ++k) {
        left = k > 1 && k < argc - 1 && !strcmp(argv[k], "-");
        absolute = absolute && (left || argv[k][0] == '/');
    }
    if (argc != R_FORMATS + 3 || !absolute) {
        fputs("usage: real LANGC NINJA GMAKE MAKE NIX_BUILD NEW_FOLDER, each one an "
              "absolute path, also that of real; `-` leaves out a build tool, and with "
              "four `-` only the compile database is tested\n", stderr);
        return 2;
    }
    umask(077);
    r_langc = argv[1];
    r_home = argv[argc - 1];
    r_setup(argv[0]);
    for (i = 0; i < R_COUNT(r_formats); ++i) {
        r_form = &r_formats[i];
        r_program = argv[2 + i];
        if (!strcmp(r_program, "-")) {
            printf("real: %s is left out\n", r_form->name);
            continue;
        }
        for (j = 0; j < R_COUNT(r_goods); ++j)
            r_good(&r_goods[j]);
        for (j = 0; j < R_COUNT(r_bads); ++j)
            r_bad(&r_bads[j]);
        r_stop();
    }
    r_compile();
    printf("real: %u checks, %u failed\n", r_checks, r_failed);
    return r_failed != 0;
}
