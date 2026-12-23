/* Check the public boundary with byte comparisons of both streams. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include "../src/runtime.h"
#include "files.h"

#include <sys/wait.h>
#include <time.h>

static int root, here;
static char db[1200], effects[1200], alias[1200], diamond[1200];
static char processes[1200];
static Digest stored;
static unsigned calls, refused, previews, starts, probes;
static char expected[32768], actual[32768], error[4096];

static void get_text(int fd, const char *file, char *buffer, unsigned cap)
{
    unsigned count;
    NEED(fs_read(fd, file, buffer, cap - 1, &count) == FS_OK);
    buffer[count] = 0;
    NEED(count == strlen(buffer));
}

#ifdef S10_NATIVE
/* Give the old cases to a compiled runner. The old expected bytes stay.
   Each start gets a new runner, so no runner is older than its plan. */
#ifndef S10_CONTROL
#define S10_CONTROL 0 /* 1: another LOC, 2: no runner; both must fail */
#endif
#define NATIVE_USAGE "usage: runner --root DIR dry-run|build|explain|impact [OPTIONS] [LOC]\n"
#define NATIVE_NO_LOC "{\"schema\":\"kiln-native-v1\",\"error\":\"PLAN_LOC\"}\n"

static int native_fd;
static const char *native_tcc;
static char native_dir[1100], native_path[1200];
static char native_out[32768], native_err[4096];
static unsigned native_starts, native_builds, native_checks, native_texts, langc_starts;

static int native_form(const char *op)
{
    return !strcmp(op, "dry-run") || !strcmp(op, "build") ||
           !strcmp(op, "explain") || !strcmp(op, "impact");
}

static void native_open(const char *base, const char *tcc)
{
    int n = snprintf(native_dir, sizeof(native_dir), "%s/kiln-native.XXXXXX", base);
    NEED(n > 0 && (size_t)n < sizeof(native_dir) && mkdtemp(native_dir));
    native_fd = open(native_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    NEED(native_fd >= 0);
    snprintf(native_path, sizeof(native_path), "%s/runner", native_dir);
    native_tcc = tcc;
}

static int native_run(const char **args)
{
    int status;
    pid_t child = fork();
    NEED(child >= 0);
    if (!child) {
        int out = openat(native_fd, "out", O_WRONLY | O_CREAT | O_TRUNC, 0600);
        int log = openat(native_fd, "err", O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (out < 0 || log < 0 || dup2(out, 1) < 0 || dup2(log, 2) < 0)
            _exit(125);
        close(out);
        close(log);
        execv(args[0], (char *const *)args);
        _exit(126);
    }
    NEED(waitpid(child, &status, 0) == child);
    get_text(native_fd, "out", native_out, sizeof(native_out));
    get_text(native_fd, "err", native_err, sizeof(native_err));
    NEED(WIFEXITED(status));
    return WEXITSTATUS(status);
}

static void native_same(int got, int code, const char *want, const char *err)
{
    if (got != code || strcmp(native_out, want) || strcmp(native_err, err))
        fprintf(stderr, "native after command %u exit %d\nwant %d %s%sgot %s%s",
                calls, got, code, want, err, native_out, native_err);
    NEED(got == code && !strcmp(native_out, want) && !strcmp(native_err, err));
}

/* The names are out, err and, after a good build, the runner. */
static void native_names(unsigned want)
{
    DIR *dir = opendir(native_dir);
    struct dirent *entry;
    unsigned count = 0;
    NEED(dir != NULL);
    while ((entry = readdir(dir)) != NULL)
        count += strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..");
    NEED(!closedir(dir) && count == want);
}

/* If the check refuses FILE, the reply is the old one and there is no runner. */
static int native_make(const char *file, const char *target, const char *want, const char *err)
{
    const char *args[11];
    char reply[256];
    unsigned n = 0;
    int code;
    args[n++] = "build/langc";
    args[n++] = "--db";
    args[n++] = db;
    args[n++] = "build";
    args[n++] = file;
    args[n++] = target;
    args[n++] = "-o";
    args[n++] = native_path;
    args[n++] = "--tcc";
    args[n++] = native_tcc;
    args[n] = NULL;
    NEED(!unlink(native_path) || errno == ENOENT);
    code = native_run(args);
    if (code) {
        native_same(code, 1, want, err);
        native_names(2);
        ++native_checks;
        return 0;
    }
    snprintf(reply, sizeof(reply),
             "{\"schema\":\"kiln-native-v1\",\"target\":\"%s\",\"form\":\"runner\"}\n", target);
    native_same(code, 0, reply, "");
    NEED(!access(native_path, X_OK));
    native_names(3);
    ++native_builds;
    return 1;
}

static void native_args(const char **args, const char *op, const char *option, const char *loc)
{
    unsigned n = 0;
    args[n++] = native_path;
    args[n++] = "--root";
    args[n++] = workspace;
    args[n++] = op;
    if (option)
        args[n++] = option;
    if (loc)
        args[n++] = loc;
    args[n] = NULL;
}

/* The usage text and stdout of an unknown LOC differ by contract. Then langc
   keeps the old bytes, and one more start gives the runner its own bytes. */
static void native_case(const char **args, const char *op, const char *option,
                        const char *loc, int code, const char *err)
{
    if (code == 2 || !strncmp(err, "langc: PLAN_LOC: ", 17)) {
        const char *own[8];
        native_args(own, op, option, loc);
        native_same(native_run(own), code, code == 2 ? "" : NATIVE_NO_LOC,
                    code == 2 ? NATIVE_USAGE : err);
        ++native_starts;
        ++native_texts;
        return;
    }
    if (S10_CONTROL == 1 && loc && !strcmp(op, "explain"))
        loc = "output/obj/a.o";
    if (S10_CONTROL != 2)
        native_args(args, op, option, loc);
}

static void native_close(void)
{
    NEED(!unlink(native_path) || errno == ENOENT);
    NEED(!unlinkat(native_fd, "out", 0) && !unlinkat(native_fd, "err", 0));
    NEED(!close(native_fd) && !rmdir(native_dir));
    printf("s10 CLI native: %u runner starts, %u runner builds, %u check replies on langc, "
           "%u runner texts, %u langc starts of %u old cases\n", native_starts, native_builds,
           native_checks, native_texts, langc_starts, calls);
    fflush(stdout);
    NEED(calls == native_starts - native_texts + langc_starts);
    NEED(native_builds == native_starts);
    NEED(native_starts == 66 && native_checks == 9 && native_texts == 3 && langc_starts == 40);
    puts("s10 CLI native: ok");
}

#endif
static void invoke(const char *op, const char *option, const char *file, const char *target,
                   const char *loc, int code, const char *want, const char *err)
{
    const char *args[14];
    unsigned n = 0;
    int status;
    pid_t child;
    args[n++] = "build/langc";
    args[n++] = "--db";
    args[n++] = db;
    if (target) {
        args[n++] = "--root";
        args[n++] = workspace;
    }
    args[n++] = op;
    if (option)
        args[n++] = option;
    args[n++] = file;
    if (target)
        args[n++] = target;
    if (loc)
        args[n++] = loc;
    args[n] = NULL;
#ifdef S10_NATIVE
    if (native_form(op) && native_make(file, target, want, err))
        native_case(args, op, option, loc, code, err);
    if (args[0] == native_path)
        ++native_starts;
    else
        ++langc_starts;
#endif
    child = fork();
    NEED(child >= 0);
    if (!child) {
        int out = openat(root, "cli.out", O_WRONLY | O_CREAT | O_TRUNC, 0600);
        int log = openat(root, "cli.err", O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (out < 0 || log < 0 || dup2(out, 1) < 0 || dup2(log, 2) < 0)
            _exit(125);
        close(out);
        close(log);
        execv(args[0], (char *const *)args);
        _exit(126);
    }
    if (code == 130) {
        unsigned i;
        struct timespec delay = {0, 1000000};
        for (i = 0; i < 5000; ++i) {
            if (!faccessat(root, "output/.kiln/work.0/out/output/obj/c.o", F_OK, 0))
                break;
            nanosleep(&delay, NULL);
        }
        if (i < 5000)
            NEED(!kill(child, SIGINT));
    }
    NEED(waitpid(child, &status, 0) == child);
    get_text(root, "cli.out", actual, sizeof(actual));
    get_text(root, "cli.err", error, sizeof(error));
    ++calls;
    if (!WIFEXITED(status) || WEXITSTATUS(status) != code ||
        strcmp(actual, want) || strcmp(error, err))
        fprintf(stderr, "command %u %s %s %s status %d\nwant %s%sgot %s%s",
                calls, op, file, target ? target : "", status, want, err, actual, error);
    NEED(WIFEXITED(status) && WEXITSTATUS(status) == code);
    NEED(!strcmp(actual, want) && !strcmp(error, err));
    if (!target && (!strcmp(op, "add") || !strcmp(op, "update"))) {
        NEED(fs_digest(root, "code.db", &stored) == FS_OK);
    } else if (stored.hex[0]) {
        Digest after;
        NEED(fs_digest(root, "code.db", &after) == FS_OK);
        NEED(!strcmp(stored.hex, after.hex));
    } else {
        NEED(faccessat(root, "code.db", F_OK, 0) && errno == ENOENT);
    }
    if (!strcmp(op, "dry-run") && !code)
        ++previews;
}

static void no_state(void)
{
    NEED(faccessat(root, "output/.kiln", F_OK, 0) && errno == ENOENT);
    NEED(faccessat(root, "output/obj/a.o", F_OK, 0) && errno == ENOENT);
}

static void refusal(const char *op, const char *file, const char *name,
                    const char *loc, const char *fixture, const char *err)
{
    get_text(here, fixture, expected, sizeof(expected));
    invoke(op, NULL, file, name, loc, 1, expected, err);
    ++refused;
    no_state();
}

static void refusals(void)
{
    unsigned i;
    for (i = 0; i < 2; ++i) {
        const char *op = i ? "build" : "dry-run";
        refusal(op, "test/s5/duplicate.kiln", "all", NULL, "test/s5/duplicate.expected",
                "langc: DUP_OUTPUT: 3:27: rules a and clash write obj/a.o; give the location one producer\n");
        refusal(op, "test/s5/cycle.kiln", "all", NULL, "test/s5/cycle.expected",
                "langc: CYCLE: 5:27: cycle at rule back; break back -> b -> back via obj/a.o, obj/b.o\n");
        refusal(op, "test/s5/lateFault.kiln", "demo", NULL, "test/s5/lateFault.expected",
                "langc: PATH_BOUNDARY: 2:25: wrong path value at 1; check the second endpoint\n");
        refusal(op, "test/s5/alias.kiln", "other", NULL, "test/s5/noTarget.plan",
                "langc: PLAN_TARGET: 0:0: unknown target; give a checked target in the file\n");
    }
    refusal("perform", "test/s6/readOutside.kiln", "bad", NULL, "test/s6/readOutside.expected",
            "langc: READ_UNDECLARED: 5:16: item bad reads undeclared src/comment.c; use an input of the selected rule\n");
    refusal("perform", "test/s6/writeOutside.kiln", "bad", NULL, "test/s6/writeOutside.expected",
            "langc: WRITE_UNDECLARED: 3:16: item bad writes undeclared obj/b.o; use an output of the selected rule\n");
    refusal("perform", "test/s5/empty.kiln", "idle", NULL, "test/s6/noEffect.reply",
            "langc: ACT_NAME: 0:0: unknown effect; give a checked Act definition in the file\n");
    refusal("explain", "test/s5/alias.kiln", "both", "source/src/seed.c", "test/s6/noLoc.reply",
            "langc: PLAN_LOC: 0:0: unknown location; give a location of the selected graph\n");
    refusal("impact", "test/s5/alias.kiln", "both", "../obj/a.o", "test/s6/noLoc.reply",
            "langc: PLAN_LOC: 0:0: unknown location; give a location of the selected graph\n");
    invoke("impact", "--force", "test/s5/alias.kiln", "both", "output/obj/a.o", 2, "",
           "usage: langc [--db DB] --root DIR OP [OPTIONS] FILE NAME [LOC]\n");
    no_state();
}

static Digest tool;

static void fixture(const char *src, const char *dst, int replace)
{
    char buf[8192];
    get_text(here, src, buf, sizeof(buf));
    if (replace) {
        char *start = strstr(buf, "0123456789abcdef");
        NEED(start != NULL && start[64] == '"');
        memcpy(start, tool.hex, 64);
    }
    NEED(fs_store(root, dst, buf, strlen(buf)) == FS_OK);
}

static void effect(const char *name, const char *reply)
{
    snprintf(expected, sizeof(expected),
             "{\"schema\":\"kiln-act-v1\",\"name\":\"%s\",\"result\":%s}\n",
             name, reply);
    invoke("perform", NULL, effects, name, NULL, 0, expected, "");
}

static void operations(void)
{
    char value[160];
    Digest digest;
    effect("fetched", "{\"Error\":\"NotFound\"}");
    put_bytes(root, "source/src/seed.c", "A\0#X", 4);
    effect("fetched", "{\"Value\":\"41002358\"}");
    effect("zero", "{\"Over\":null}");
    effect("names", "{\"Error\":\"NotDirectory\"}");
    sha3_256(digest.hex, "A\0#X", 4);
    snprintf(value, sizeof(value), "{\"Value\":\"%s\"}", digest.hex);
    effect("hashed", value);
    effect("saved", "{\"Value\":null}");
    exact_file(root, "output/obj/a.o", "A\0", 2);
    effect("emptyWrite", "{\"Value\":null}");
    exact_file(root, "output/obj/a.o", "", 0);
    effect("removed", "{\"Value\":null}");
    effect("removed", "{\"Error\":\"NotFound\"}");
    NEED(!unlinkat(root, "source/src/seed.c", 0));
    NEED(!mkdirat(root, "source/src/seed.c", 0700));
    put_bytes(root, "source/src/seed.c/b", "", 0);
    put_bytes(root, "source/src/seed.c/a", "", 0);
    effect("names", "{\"Value\":[\"61\",\"62\"]}");
    effect("noNames", "{\"Over\":null}");
    NEED(!renameat(root, "source/src/seed.c", root, "source/src/dir"));
    put_bytes(root, "source/src/seed.c", "A", 1);
    put_bytes(root, "source/src/comment.c", "B", 1);
    no_state();
}

#define ALL "[[\"a\",0],[\"b\",1],[\"c\",2],[\"d\",3]]"
#define BOTH "[[\"a\",0],[\"other\",0]]"
#define NONE "{\"Miss\":{\"reason\":\"NoEntry\"}}"
#define LEAF "{\"slot\":0,\"rule\":\"a\",\"decision\":" NONE ",\"parents\":[]}"
#define MID(S,N) "{\"slot\":" S ",\"rule\":\"" N "\",\"decision\":{\"Pending\":[0]},\"parents\":[" LEAF "]}"

static void queries(void)
{
    invoke("dry-run", NULL, diamond, "all", NULL, 0,
           "{\"schema\":\"kiln-dry-v1\",\"target\":\"all\",\"slots\":" ALL
           ",\"hit\":[],\"will-run\":[0],\"may-run\":[1,2,3],\"blocked\":[],\"faults\":[]}\n", "");
    invoke("explain", NULL, diamond, "all", "output/obj/app", 0,
           "{\"schema\":\"kiln-explain-v1\",\"target\":\"all\",\"location\":\"output/obj/app\","
           "\"tree\":{\"slot\":3,\"rule\":\"d\",\"decision\":{\"Pending\":[1,2]},\"parents\":["
           MID("1", "b") "," MID("2", "c") "]}}\n", "");
    invoke("impact", NULL, diamond, "all", "source/src/comment.c", 0,
           "{\"schema\":\"kiln-impact-v1\",\"target\":\"all\",\"location\":\"source/src/comment.c\","
           "\"slots\":" ALL ",\"reachable\":[1,3]}\n", "");
    invoke("dry-run", NULL, "test/s5/alias.kiln", "both", NULL, 0,
           "{\"schema\":\"kiln-dry-v1\",\"target\":\"both\",\"slots\":" BOTH
           ",\"hit\":[],\"will-run\":[],\"may-run\":[],\"blocked\":[0],\"faults\":[[0,\"Tool\",null]]}\n", "");
    no_state();
}

/* Assemble the S5 labels independently of the CLI and its parser. */
static void sample_cmd(BuildCmd *c)
{
    strcpy(c->tool.path, "/tools/cc");
    c->tool.digest = tool;
    c->tool.deterministic = 1;
    c->cwd = path_of("obj/work", 0);
    c->seconds = 30;
    c->stdout_cap = 1024;
    c->stderr_cap = 512;
    c->envc = 1;
    strcpy(c->env[0].name, "LANG");
    strcpy(c->env[0].value, "C");
}

static Digest model_key(Digest data, int retry)
{
    BuildGraph g = {0};
    BuildIssue issue;
    BuildRule *r = &g.rule[0];
    BuildCmd *c = &r->cmd;
    ModelInput input = {0};
    ModelResult result;
    g.capacity = g.count = 2;
    g.worker_cap = g.workers = 1;
    sample_cmd(c);
    c->argc = 2;
    c->args[0].kind = ARG_READ;
    c->args[0].loc = path_of("src/seed.c", 1);
    c->args[1].kind = ARG_WRITE;
    c->args[1].loc = path_of(retry ? "obj/c.o" : "obj/a.o", 0);
    if (retry) {
        c->argc = 3;
        c->args[2].kind = ARG_LITERAL;
        strcpy(c->args[2].loc.path, "wait");
    }
    r->count = 1;
    r->outputs[0] = c->args[1].loc;
    g.rule[1] = *r;
    NEED(build_graph(&g, &issue) == BUILD_OK);
    input.count = 1;
    input.source[0].loc = c->args[0].loc;
    input.source[0].digest = data;
    input.outcome[0].count = 1;
    input.outcome[0].writes[0].loc = r->outputs[0];
    input.outcome[0].writes[0].digest = data;
    NEED(model_run(&g, &input, "+0-0", &result));
    return result.store.entry[0].key;
}

#define MISS_DRY "{\"schema\":\"kiln-dry-v1\",\"target\":\"both\",\"slots\":" BOTH \
                 ",\"hit\":[],\"will-run\":[0],\"may-run\":[],\"blocked\":[],\"faults\":[]}\n"
#define HIT_DRY "{\"schema\":\"kiln-dry-v1\",\"target\":\"both\",\"slots\":" BOTH \
                ",\"hit\":[0],\"will-run\":[],\"may-run\":[],\"blocked\":[],\"faults\":[]}\n"

static void alias_run(const char *option, const char *choice, unsigned count)
{
    Digest data, key;
    NEED(fs_digest(root, "source/src/seed.c", &data) == FS_OK);
    key = model_key(data, 0);
    invoke("dry-run", option, alias, "both", NULL, 0, count ? MISS_DRY : HIT_DRY, "");
    snprintf(expected, sizeof(expected),
             "{\"schema\":\"kiln-build-v1\",\"target\":\"both\",\"slots\":" BOTH
             ",\"status\":\"Ok\",\"starts\":%u,\"executed\":%s,\"hit\":%s,\"steps\":["
             "{\"slot\":0,\"status\":\"Ok\",\"starts\":%u,\"decision\":%s,\"key\":\"%s\","
             "\"outputs\":[[\"output/obj/a.o\",\"%s\"]],\"process\":%s}]}\n",
             count, count ? "[0]" : "[]", count ? "[]" : "[0]", count, choice,
             key.hex, data.hex, count ? "{\"Exit\":[0,\"\",\"\"]}" : "null");
    invoke("build", option, alias, "both", NULL, 0, expected, "");
    starts += count;
}

static void builds(void)
{
    char hit[200], reason[512];
    Digest a, b, key;
    effect("invoked", "{\"Exit\":[0,\"\",\"\"]}");
    ++probes;
    NEED(faccessat(root, "output/obj/a.o", F_OK, 0) && errno == ENOENT);
    alias_run("--check-det", NONE, 2);
    exact_file(root, "output/obj/a.o", "A", 1);
    sha3_256(a.hex, "A", 1);
    sha3_256(b.hex, "B", 1);
    key = model_key(a, 0);
    snprintf(hit, sizeof(hit), "{\"Hit\":\"%s\"}", key.hex);
    snprintf(expected, sizeof(expected),
             "{\"schema\":\"kiln-explain-v1\",\"target\":\"both\",\"location\":\"output/obj/a.o\","
             "\"tree\":{\"slot\":0,\"rule\":\"a\",\"decision\":%s,\"parents\":[]}}\n", hit);
    invoke("explain", NULL, alias, "both", "output/obj/a.o", 0, expected, "");
    NEED(!unlinkat(root, "output/obj/a.o", 0));
    invoke("dry-run", NULL, alias, "both", NULL, 0, HIT_DRY, "");
    NEED(faccessat(root, "output/obj/a.o", F_OK, 0) && errno == ENOENT);
    alias_run(NULL, hit, 0);
    exact_file(root, "output/obj/a.o", "A", 1);
    alias_run("--force", "{\"Miss\":{\"reason\":\"Forced\",\"name\":\"/tools/cc\"}}", 1);
    put_bytes(root, "source/src/seed.c", "B", 1);
    snprintf(reason, sizeof(reason),
             "{\"Miss\":{\"reason\":\"SourceChanged\",\"name\":\"source/src/seed.c\","
             "\"old\":\"%s\",\"new\":\"%s\"}}", a.hex, b.hex);
    alias_run(NULL, reason, 1);
    exact_file(root, "output/obj/a.o", "B", 1);
    put_bytes(root, "source/src/seed.c", "A", 1);
    alias_run(NULL, hit, 0);
    exact_file(root, "output/obj/a.o", "A", 1);
}

static void raw(const char *name, const char *result, int started)
{
    snprintf(expected, sizeof(expected),
             "{\"schema\":\"kiln-act-v1\",\"name\":\"%s\",\"result\":%s}\n", name, result);
    invoke("perform", NULL, processes, name, NULL, 0, expected, "");
    NEED(faccessat(root, "output/obj/a.o", F_OK, 0) && errno == ENOENT);
    probes += started;
}

static void single_miss(const char *target, const char *slot, const char *option)
{
    snprintf(expected, sizeof(expected),
             "{\"schema\":\"kiln-dry-v1\",\"target\":\"%s\",\"slots\":[[\"%s\",0]],"
             "\"hit\":[],\"will-run\":[0],\"may-run\":[],\"blocked\":[],\"faults\":[]}\n",
             target, slot);
    invoke("dry-run", option, processes, target, NULL, 0, expected, "");
}

static void bad_result(const char *target, const char *name, const char *status,
                       const char *process, unsigned runs, int code)
{
    const char *option = runs == 2 ? "--check-det" : NULL;
    single_miss(target, name, option);
    snprintf(expected, sizeof(expected),
             "{\"schema\":\"kiln-build-v1\",\"target\":\"%s\",\"slots\":[[\"%s\",0]],"
             "\"status\":\"%s\",\"starts\":%u,\"executed\":[0],\"hit\":[],\"steps\":["
             "{\"slot\":0,\"status\":\"%s\",\"starts\":%u,\"decision\":" NONE ",\"process\":%s}]}\n",
             target, name, status, runs, status, runs, process);
    invoke("build", option, processes, target, NULL, code, expected, "");
    starts += runs;
    NEED(faccessat(root, "output/obj/a.o", F_OK, 0) && errno == ENOENT);
    NEED(faccessat(root, "output/obj/c.o", F_OK, 0) && errno == ENOENT);
    NEED(faccessat(root, "output/.kiln/work.0", F_OK, 0) && errno == ENOENT);
    single_miss(target, name, option);
}

static void process_replies(void)
{
    Digest data, key;
    char signal_reply[256];
    raw("exitProbe", "{\"Exit\":[7,\"\",\"\"]}", 1);
    snprintf(signal_reply, sizeof(signal_reply), "{\"Signal\":[%d,\"6f7574\",\"6f6f7073\"]}", SIGTERM);
    raw("signalProbe", signal_reply, 1);
    raw("timeoutProbe", "{\"Timeout\":[\"72756e6e696e67\",\"\"]}", 1);
    raw("overProbe", "{\"Over\":null}", 1);
    NEED(!renameat(root, "bin/tools/cc", root, "bin/tools/held"));
    raw("exitProbe", "{\"SpawnFault\":\"NotFound\"}", 0);
    NEED(!renameat(root, "bin/tools/held", root, "bin/tools/cc"));
    bad_result("extra", "leak", "WRITE_UNDECLARED", "{\"Exit\":[0,\"\",\"\"]}", 1, 1);
    bad_result("absent", "omit", "MISSING_OUTPUT", "{\"Exit\":[0,\"\",\"\"]}", 1, 1);
    bad_result("unstable", "vary", "NONDETERMINISTIC", "{\"Exit\":[0,\"\",\"\"]}", 2, 1);
    bad_result("pauseBuild", "slow", "Timeout", "{\"Timeout\":[\"72756e6e696e67\",\"\"]}", 1, 1);
    snprintf(signal_reply, sizeof(signal_reply), "{\"Signal\":[%d,\"\",\"\"]}", SIGKILL);
    bad_result("resumeBuild", "retryAction", "Interrupted", signal_reply, 1, 130);
    sha3_256(data.hex, "A", 1);
    key = model_key(data, 1);
    snprintf(expected, sizeof(expected),
             "{\"schema\":\"kiln-build-v1\",\"target\":\"resumeBuild\",\"slots\":[[\"retryAction\",0]],"
             "\"status\":\"Ok\",\"starts\":1,\"executed\":[0],\"hit\":[],\"steps\":["
             "{\"slot\":0,\"status\":\"Ok\",\"starts\":1,\"decision\":" NONE ",\"key\":\"%s\","
             "\"outputs\":[[\"output/obj/c.o\",\"%s\"]],\"process\":{\"Exit\":[0,\"\",\"\"]}}]}\n",
             key.hex, data.hex);
    invoke("build", NULL, processes, "resumeBuild", NULL, 0, expected, "");
    ++starts;
    exact_file(root, "output/obj/c.o", "A", 1);
}

static void cut_after_write(unsigned step)
{
    if (step == 1)
        raise(SIGKILL);
}

static void read_after_crash(void)
{
    BuildTree tree;
    ActionRecord prior = {0}, next;
    ActionJob job = {0};
    pid_t child;
    int status;
    prior.count = 1;
    prior.outputs[0].loc = path_of("obj/a.o", 0);
    NEED(tree_open(&tree, workspace, TREE_BUILD) == FS_OK);
    NEED(cache_last(&tree, &prior, &next));
    sha3_256(next.command.hex, "other", 5);
    NEED(key_finish(&next));
    sha3_256(next.outputs[0].digest.hex, "X", 1);
    NEED(fs_store(root, "out/output/obj/a.o", "X", 1) == FS_OK);
    job.fd = root;
    NEED(cache_upload(&tree, &job, &next) == FS_OK);
    child = fork();
    NEED(child >= 0);
    if (!child) {
        cache_install(&tree, &next, 1, NULL, cut_after_write);
        _exit(111);
    }
    NEED(waitpid(child, &status, 0) == child);
    NEED(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
    tree_close(&tree);
    exact_file(root, "output/obj/a.o", "X", 1);
    invoke("dry-run", NULL, alias, "both", NULL, 0, HIT_DRY, "");
    exact_file(root, "output/obj/a.o", "X", 1);
    effect("generated", "{\"Value\":\"41\"}");
    exact_file(root, "output/obj/a.o", "A", 1);
    NEED(faccessat(root, "output/.kiln/pending", F_OK, 0) && errno == ENOENT);
}

#define NO_LAWS "\"reused\":0,\"obligations\":[],\"diagnostics\":[]}\n"
#define ARMS "\"reused\":0,\"obligations\":[" \
    "{\"name\":\"Arms.files\",\"kind\":\"law\",\"ok\":true}," \
    "{\"name\":\"Arms.limits\",\"kind\":\"law\",\"ok\":true}," \
    "{\"name\":\"Arms.processArms\",\"kind\":\"law\",\"ok\":true}," \
    "{\"name\":\"Arms.processes\",\"kind\":\"law\",\"ok\":true}," \
    "{\"name\":\"Arms.size\",\"kind\":\"law\",\"ok\":true}],\"diagnostics\":[]}\n"

static void stored_imports(void)
{
    char path[1200], view[1200], source[2048], imported[2048], hit[128];
    Digest data, key;
    get_text(here, "test/s5/alias.kiln", source, sizeof(source));
    NEED(strchr(source, '\n'));
    snprintf(imported, sizeof(imported), "import Model%s", strchr(source, '\n'));
    NEED(fs_store(root, "Live.kiln", imported, strlen(imported)) == FS_OK);
    snprintf(alias, sizeof(alias), "%s/Live.kiln", workspace);
    invoke("dry-run", NULL, alias, "both", NULL, 1,
           "{\"schema\":\"kiln-check-v1\",\"ok\":false,\"counts\":{\"parsed\":5,\"typed\":0,"
           "\"laws_discharged\":0,\"tests_passed\":0,\"circuit_rows\":0},\"diagnostics\":["
           "{\"code\":\"IMPORT_MISSING\",\"def\":\"\",\"line\":1,\"col\":8,"
           "\"message\":\"missing import or reference\","
           "\"hint\":\"check the path, module, selection or hash\"}]}\n",
           "langc: IMPORT_MISSING: 1:8: missing import or reference; check the path, module, selection or hash\n");
    ++refused;
    snprintf(path, sizeof(path), "%s/s5/Model.kiln", workspace);
    invoke("add", NULL, path, NULL, NULL, 0,
           "{\"ok\":true,\"checked\":16,\"known\":0," NO_LAWS, "");
    invoke("update", NULL, path, NULL, NULL, 0,
           "{\"ok\":true,\"checked\":0,\"known\":16," NO_LAWS, "");
    invoke("add", NULL, "test/s6/Arms.kiln", NULL, NULL, 0,
           "{\"ok\":true,\"checked\":15,\"known\":0," ARMS, "");
    invoke("update", NULL, "test/s6/Arms.kiln", NULL, NULL, 0,
           "{\"ok\":true,\"checked\":0,\"known\":15," ARMS, "");
    get_text(here, "test/s5/alias.expected", expected, sizeof(expected));
    invoke("check", "--json", alias, NULL, NULL, 0, expected, "");
    sha3_256(data.hex, "A", 1);
    key = model_key(data, 0);
    snprintf(hit, sizeof(hit), "{\"Hit\":\"%s\"}", key.hex);
    alias_run(NULL, hit, 0);
    alias_run("--force", "{\"Miss\":{\"reason\":\"Forced\",\"name\":\"/tools/cc\"}}", 1);
    snprintf(view, sizeof(view), "%s/view", workspace);
    invoke("export", NULL, view, NULL, NULL, 0, "{\"ok\":true,\"modules\":2,\"pins\":0}\n", "");
    snprintf(path, sizeof(path), "%s/view/Arms.kiln", workspace);
    get_text(here, "test/s6/Arms.expected", expected, sizeof(expected));
    invoke("check", "--json", path, NULL, NULL, 0, expected, "");
    fixture("test/s5/alias.kiln", "view/alias.kiln", 0);
    snprintf(alias, sizeof(alias), "%s/view/alias.kiln", workspace);
    alias_run(NULL, hit, 0);
    exact_file(root, "output/obj/a.o", "A", 1);
}

#include "edits.h"

static void diamond_edits(const char *base)
{
    unsigned n = calls, dry = previews, ran = starts;
    compare_edits(base);
    NEED(calls == n + 24 && previews == dry + 8 && starts == ran + 27);
    puts("s6 CLI diamond: ok (24 exact replies, 8 predictions, 11 build and 16 clean starts)");
}

int main(int argc, char **argv)
{
#ifdef S10_NATIVE
    NEED(argc == 3);
    native_open(argv[1], argv[2]);
#else
    NEED(argc == 2);
#endif
    root = test_tree(argv[1]);
    here = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    NEED(here >= 0);
    snprintf(db, sizeof(db), "%s/code.db", workspace);
    snprintf(effects, sizeof(effects), "%s/s6/Effects.kiln", workspace);
    snprintf(processes, sizeof(processes), "%s/s6/Processes.kiln", workspace);
    snprintf(alias, sizeof(alias), "%s/s5/alias.kiln", workspace);
    snprintf(diamond, sizeof(diamond), "%s/s5/diamond.kiln", workspace);
    refusals();
    NEED(fs_digest(here, "build/test-tool", &tool) == FS_OK);
    NEED(fs_copy(here, "build/test-tool", root, "bin/tools/cc", 0700, &tool) == FS_OK);
    fixture("test/s5/Model.kiln", "s5/Model.kiln", 1);
    fixture("test/s5/alias.kiln", "s5/alias.kiln", 0);
    fixture("test/s5/diamond.kiln", "s5/diamond.kiln", 0);
    fixture("test/s6/Effects.kiln", "s6/Effects.kiln", 0);
    fixture("test/s6/Processes.kiln", "s6/Processes.kiln", 0);
    operations();
    queries();
    process_replies();
    builds();
    read_after_crash();
    stored_imports();
    NEED(!close(root));
    printf("s6 CLI: ok (%u exact replies, %u checked refusals, %u predictions, "
           "%u build starts, %u probe starts)\n", calls, refused, previews, starts, probes);
    diamond_edits(argv[1]);
#ifdef S10_NATIVE
    native_close();
#endif
    NEED(!close(here));
    return 0;
}
