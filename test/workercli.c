/* Match both CLI streams and the exit. No query may acquire a writer
   or create state. Keep these observations separate from the S6 CLI. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include "domain.h"
#include "exec.h"
#include <sys/file.h>

static int root, logdir;
static unsigned exact, refusals, predictions, starts;
static char db[1200], path[1200], answer[8192];
static Digest image, side, value;
static const char *usage =
    "usage: langc [--db DB] --root DIR OP [OPTIONS] FILE NAME [LOC]\n";
static const char *general =
    "usage: langc --version | langc fmt [--check] FILE | langc [--db DB] "
    "check --json FILE | plan FILE TARGET | add FILE | update FILE | rename NAME NEW | "
    "export DIR | query FORM KEY\n";

#ifdef S10_NATIVE
/* Start a compiled runner for dry-run and build. Two plans here pass the
   check of FILE. Make the runner of each one once, after the tool digest
   is in the file, and outside the tree under test. The other cases have
   no runner form: count them, so that no case can fall back unseen. */
enum { KEPT_PLAN, KEPT_CHECK, KEPT_HOOK, KEPT_KINDS };
static const char *runner_usage =
    "usage: runner --root DIR dry-run|build|explain|impact [OPTIONS] [LOC]\n";
static unsigned runners, compilers, barred, kept[KEPT_KINDS];
static int home;
static char homepath[1100], *compiler;

static void open_home(char *tool)
{
    int n = snprintf(homepath, sizeof(homepath), "%s.native", workspace);
    NEED(n > 0 && (size_t)n < sizeof(homepath));
    NEED(!mkdir(homepath, 0700));
    home = open(homepath, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    NEED(home >= 0 && !mkdirat(home, "bin", 0700));
    compiler = tool;
}

static unsigned made(void)
{
    int fd = openat(home, "bin", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    DIR *dir = fd < 0 ? NULL : fdopendir(fd);
    struct dirent *entry;
    unsigned n = 0;
    NEED(dir);
    while ((entry = readdir(dir)))
        n += strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..");
    NEED(!closedir(dir));
    return n;
}

/* A refused plan gives the reply of plan, no runner and no part file. The
   compiler path is absent, so a compiler start would change the reply. */
static void no_runner(char *file, char *name)
{
    static char text[65536];
    char out[1200], absent[1200], errors[4096], label[32], other[32];
    char *plan[] = {"build/langc", "--db", db, "plan", file, name, NULL};
    char *make[] = {"build/langc", "--db", db, "build", file, name,
                    "-o", out, "--tcc", absent, NULL};
    unsigned before = made();
    combine(out, sizeof(out), homepath, "bin/refused");
    combine(absent, sizeof(absent), homepath, "absent");
    snprintf(label, sizeof(label), "plan.%u.out", ++barred);
    snprintf(other, sizeof(other), "plan.%u.err", barred);
    command(home, plan, label, other, 1);
    whole(home, label, text, sizeof(text));
    NEED(whole(home, other, errors, sizeof(errors)));
    snprintf(label, sizeof(label), "refuse.%u", barred);
    reply(home, label, make, 1, text, errors);
    NEED(made() == before);
}

static void make_runner(unsigned slot, char *file, char *name, char *out, size_t size)
{
    static unsigned ready[2];
    char label[32], expected[160];
    char *make[] = {"build/langc", "--db", db, "build", file, name,
                    "-o", out, "--tcc", compiler, NULL};
    snprintf(label, sizeof(label), "bin/runner.%u", slot);
    combine(out, size, homepath, label);
    if (ready[slot])
        return;
    snprintf(label, sizeof(label), "make.%u", slot);
    snprintf(expected, sizeof(expected),
             "{\"schema\":\"kiln-native-v1\",\"target\":\"%s\",\"form\":\"runner\"}\n", name);
    reply(home, label, make, 0, expected, "");
    ready[slot] = 1;
    NEED(made() == ++compilers);
}

/* Return zero for a case that stays on langc. A runner has its own usage
   text. Each other byte and each exit is the one of langc. */
static int native(const char *label, char **args, int code, const char *expected,
                  const char *err)
{
    char out[1200], *start[16], *file, *name;
    unsigned count = 0, i, n = 0;
    int policies;
    while (args[count])
        ++count;
    if (strcmp(args[0], "build/langc")) {
        ++kept[KEPT_HOOK];
        return 0;
    }
    if (strcmp(args[3], "--root")) {
        NEED(!strcmp(args[3], "check"));
        ++kept[KEPT_CHECK];
        return 0;
    }
    NEED(count >= 8 && count < 16);
    NEED(!strcmp(args[5], "dry-run") || !strcmp(args[5], "build"));
    file = args[count - 2];
    name = args[count - 1];
    policies = !strcmp(file, path) && !strcmp(name, "policy");
    if (!policies && (strcmp(file, "test/s5/empty.kiln") || strcmp(name, "noneNeeded"))) {
        if (!strcmp(args[5], "dry-run"))
            no_runner(file, name);
        ++kept[KEPT_PLAN];
        return 0;
    }
    make_runner(policies ? 0 : 1, file, name, out, sizeof(out));
    start[n++] = out;
    for (i = 3; i < count - 2; ++i)
        start[n++] = args[i];
    start[n] = NULL;
#ifdef S10_WRONG
    for (i = 0; i < n; ++i)
        if (!strcmp(start[i], "--events"))
            start[i] = "--keep-going";
#endif
    ++runners;
    reply(logdir, label, start, code, expected, err == usage ? runner_usage : err);
    return 1;
}

#endif
static void check_reply(char **args, int code, const char *expected, const char *err)
{
    char label[32];
    snprintf(label, sizeof(label), "cli.%u", ++exact);
#ifdef S10_NATIVE
    if (!native(label, args, code, expected, err))
#endif
    reply(logdir, label, args, code, expected, err);
    NEED(faccessat(root, "code.db", F_OK, 0) && errno == ENOENT);
}

#define TOOL "build/langc", "--db", db
#define ROOT TOOL, "--root", workspace
#define ARGS(...) ((char *[]){__VA_ARGS__, NULL})

static void no_state(void)
{
    NEED(faccessat(root, "output/.kiln", F_OK, 0) && errno == ENOENT);
    NEED(faccessat(root, "output/obj/a.o", F_OK, 0) && errno == ENOENT);
    NEED(faccessat(root, "output/obj/c.o", F_OK, 0) && errno == ENOENT);
}

static void refused(const char *file, char *name, const char *message)
{
    char src[160], fixture[160];
    snprintf(src, sizeof(src), "test/%s.kiln", file);
    snprintf(fixture, sizeof(fixture), "test/%s.expected", file);
    whole(AT_FDCWD, fixture, answer, sizeof(answer));
    check_reply(ARGS(TOOL, "check", "--memory", src, name), 1, answer, message);
    check_reply(ARGS(ROOT, "dry-run", src, name), 1, answer, message);
    check_reply(ARGS(ROOT, "build", "--keep-going", "--events", src, name), 1, answer, message);
    refusals += 3;
    no_state();
}

static void invalid(void)
{
    refused("s5/duplicate", "all",
            "langc: DUP_OUTPUT: 3:27: rules a and clash write obj/a.o; give the location one producer\n");
    refused("s5/cycle", "all",
            "langc: CYCLE: 5:27: cycle at rule back; break back -> b -> back via obj/a.o, obj/b.o\n");
    refused("s5/missing", "all",
            "langc: MISSING_INPUT: 2:27: rule b needs obj/a.o; include its producer or read a source\n");
    refused("s5/lateFault", "demo",
            "langc: PATH_BOUNDARY: 2:25: wrong path value at 1; check the second endpoint\n");
    refused("s5/workers", "all",
            "langc: CAP_EXCEEDED: 2:27: target all requests 2 workers with bound 1; "
            "use at least one worker within the bound\n");
    refused("s5/zero", "all",
            "langc: CAP_EXCEEDED: 1:27: target all requests 0 workers with bound 1; "
            "use at least one worker within the bound\n");
    refused("s5/workerOverflow", "all",
            "langc: CAP_EXCEEDED: 1:27: target all requests 9 workers with bound 8; "
            "use at least one worker within the bound\n");
    refused("s7/packCount", "bad",
            "langc: CAP_EXCEEDED: 2:18: too many source packages; use at most one packArg per command\n");
    refused("s7/packRoot", "bad",
            "langc: BUILD_POINT: 4:18: expected a source; select a source location\n");
    whole(AT_FDCWD, "test/s5/noTarget.plan", answer, sizeof(answer));
    check_reply(ARGS(TOOL, "check", "--memory", "test/s5/alias.kiln", "other"), 1, answer,
         "langc: PLAN_TARGET: 0:0: unknown target; give a checked target in the file\n");
    ++refusals;
    check_reply(ARGS(ROOT, "build", "--events", "--keep-going", path, "policy"), 2, "", usage);
    check_reply(ARGS(ROOT, "build", "--events", "--events", path, "policy"), 2, "", usage);
    check_reply(ARGS(ROOT, "build", "--keep-going", "--keep-going", path, "policy"), 2, "", usage);
    check_reply(ARGS(ROOT, "build", "--workers", "3", path, "policy"), 2, "", usage);
    check_reply(ARGS(ROOT, "dry-run", "--keep-going", path, "policy"), 2, "", usage);
    check_reply(ARGS(ROOT, "dry-run", "--events", path, "policy"), 2, "", usage);
    check_reply(ARGS(TOOL, "check", "--memory", path), 2, "", general);
    check_reply(ARGS(TOOL, "check", "--memory", "--force", path), 2, "", general);
    check_reply(ARGS(TOOL, "check", "--memory", path, "--events"), 2, "", general);
    no_state();
}

static void queries(void)
{
    char *empty = "test/s5/empty.kiln";
    check_reply(ARGS(TOOL, "check", "--memory", "test/s5/eight.kiln", "every"), 0,
                "{\"schema\":\"kiln-memory-v1\",\"target\":\"every\",\"slots\":8,"
                "\"worker_cap\":8,\"workers\":8,\"fixed\":2097152,\"stack\":8388608,"
                "\"per_worker\":393216,\"bytes\":13631488}\n", "");
    whole(AT_FDCWD, "test/s7/diamond.memory", answer, sizeof(answer));
    check_reply(ARGS(TOOL, "check", "--memory", "test/s5/diamond.kiln", "all"),
                0, answer, "");
    check_reply(ARGS(TOOL, "check", "--memory", path, "policy"), 0,
                "{\"schema\":\"kiln-memory-v1\",\"target\":\"policy\",\"slots\":4,"
                "\"worker_cap\":2,\"workers\":1,\"fixed\":2097152,\"stack\":8388608,"
                "\"per_worker\":393216,\"bytes\":10878976}\n", "");
    NEED(!flock(root, LOCK_SH | LOCK_NB));
    check_reply(ARGS(ROOT, "dry-run", empty, "noneNeeded"), 0,
                "{\"schema\":\"kiln-dry-v1\",\"target\":\"noneNeeded\",\"slots\":[],"
                "\"hit\":[],\"will-run\":[],\"may-run\":[],\"blocked\":[],\"faults\":[]}\n", "");
    ++predictions;
    no_state();
    NEED(!flock(root, LOCK_UN));
    whole(AT_FDCWD, "test/s7/empty.events", answer, sizeof(answer));
    check_reply(ARGS(ROOT, "build", "--events", empty, "noneNeeded"), 0, answer, "");
}

static void fixture(void)
{
    static ModelInput in;
    static ModelResult result;
    BuildGraph g = {0};
    BuildIssue issue;
    BuildRule *r = &g.rule[0];
    char text[4096], *p;
    image = copy_tool(root, "build/test-tool", "/tools/cc");
    put_bytes(root, "source/src/comment.c", "B", 1);
    NEED(!mkdirat(root, "s5", 0700) && !mkdirat(root, "s7", 0700));
    whole(AT_FDCWD, "test/s5/Model.kiln", text, sizeof(text));
    p = strstr(text, "0123456789abcdef");
    NEED(p && p[64] == '"');
    memcpy(p, image.hex, 64);
    put_bytes(root, "s5/Model.kiln", text, strlen(text));
    whole(AT_FDCWD, "test/s7/Policies.kiln", text, sizeof(text));
    put_bytes(root, "s7/Policies.kiln", text, strlen(text));
    /* The key has no graph or lane number. Compute the independent
       result for the spare action on its own. */
    g.workers = g.worker_cap = g.count = g.capacity = 1;
    action(r, image, "");
    r->cmd.argc = 0;
    r->cmd.seconds = 30;
    r->cmd.stdout_cap = 1024;
    r->cmd.stderr_cap = 512;
    r->cmd.envc = 1;
    strcpy(r->cmd.env[0].name, "LANG");
    strcpy(r->cmd.env[0].value, "C");
    argument(r, ARG_READ, "src/comment.c", 1);
    argument(r, ARG_WRITE, "obj/c.o", 0);
    NEED(build_graph(&g, &issue) == BUILD_OK);
    sha3_256(value.hex, "B", 1);
    in.count = 1;
    in.source[0].loc = r->cmd.args[0].loc;
    in.source[0].digest = value;
    in.outcome[0].status = SUCCESS;
    in.outcome[0].count = 1;
    in.outcome[0].writes[0].loc = r->outputs[0];
    in.outcome[0].writes[0].digest = value;
    NEED(model_run(&g, &in, "+0-0", &result) && result.finished == 1);
    side = result.store.entry[0].key;
}

#define POLICY "\"target\":\"policy\",\"slots\":[[\"broken\",0],[\"spare\",1],[\"twin\",1],[\"b\",3]]"
#define BLOCK(S) "{\"slot\":" #S ",\"status\":\"Blocked\",\"starts\":0," \
                 "\"decision\":{\"Blocked\":[\"Blocked\",null]},\"process\":null}"
#define NONE "{\"Miss\":{\"reason\":\"NoEntry\"}}"
#define FORCED "{\"Miss\":{\"reason\":\"Forced\",\"name\":\"/tools/cc\"}}"
#define REPEAT "[\"own\",1,0,2,1,1],[\"start\",1,0,2,1,1],[\"exit\",1,0,2,1,0],"
#define FIRST "[\"own\",1,0,1,1,1],[\"start\",1,0,1,1,1],[\"exit\",1,0,1,1,0],"

#define DAMAGED(S) "{\"slot\":" #S ",\"status\":\"Cache\",\"starts\":0," \
                   "\"decision\":{\"Blocked\":[\"Cache\",\"Io\"]},\"error\":\"Io\",\"process\":null}"

static void damaged_journal(void)
{
    const char *name = "output/.kiln/pending";
    put_bytes(root, name, "broken", 6);
    check_reply(ARGS(ROOT, "dry-run", path, "policy"), 0,
                "{\"schema\":\"kiln-dry-v1\"," POLICY
                ",\"hit\":[],\"will-run\":[],\"may-run\":[],\"blocked\":[0,1,3],"
                "\"faults\":[[0,\"Cache\",\"Io\"],[1,\"Cache\",\"Io\"],[3,\"Cache\",\"Io\"]]}\n", "");
    ++predictions;
    exact_file(root, name, "broken", 6);
    check_reply(ARGS(ROOT, "build", "--events", path, "policy"), 1,
                "{\"schema\":\"kiln-build-v1\"," POLICY
                ",\"status\":\"Cache\",\"starts\":0,\"executed\":[],\"hit\":[],"
                "\"steps\":[" DAMAGED(0) "," DAMAGED(1) "," DAMAGED(3) "],"
                "\"peak\":0,\"child_peak\":0,\"visits\":\"\",\"events\":["
                "[\"block\",0,null,0,0,0],[\"block\",1,null,0,0,0],[\"block\",3,null,0,0,0]]}\n", "");
    exact_file(root, name, "broken", 6);
    NEED(!renameat(root, name, root, "saved.intent"));
}

static void policy(int keep, int force, int warm)
{
    char step[1024], events[1024], decision[256];
    char *both[] = {ROOT, "build", "--force", "--check-det", "--keep-going",
                    "--events", path, "policy", NULL};
    char *cont[] = {ROOT, "build", "--keep-going", "--events", path, "policy", NULL};
    char *stop[] = {ROOT, "build", "--events", path, "policy", NULL};
    char *dry[] = {ROOT, "dry-run", path, "policy", NULL};
    char *forced[] = {ROOT, "dry-run", "--force", "--check-det", path, "policy", NULL};
    int hit = warm && !force, runs = keep && !hit ? (force ? 2 : 1) : 0;
    int n = snprintf(answer, sizeof(answer), "{\"schema\":\"kiln-dry-v1\"," POLICY
                     ",\"hit\":%s,\"will-run\":%s,\"may-run\":[3],\"blocked\":[],\"faults\":[]}\n",
                     hit ? "[1]" : "[]", hit ? "[0]" : "[0,1]");
    NEED(n > 0 && (size_t)n < sizeof(answer));
    NEED(!flock(root, LOCK_SH | LOCK_NB));
    check_reply(force ? forced : dry, 0, answer, "");
    NEED(!flock(root, LOCK_UN));
    ++predictions;
    if (!keep) {
        strcpy(step, BLOCK(1));
        strcpy(events, "[\"block\",1,null,0,0,0],");
    } else {
        if (hit)
            snprintf(decision, sizeof(decision), "{\"Hit\":\"%s\"}", side.hex);
        else
            strcpy(decision, force ? FORCED : NONE);
        n = snprintf(step, sizeof(step),
                     "{\"slot\":1,\"status\":\"Ok\",\"starts\":%u,\"decision\":%s,"
                     "\"key\":\"%s\",\"outputs\":[[\"output/obj/c.o\",\"%s\"]],\"process\":%s}",
                     runs, decision, side.hex, value.hex, hit ? "null" : "{\"Exit\":[0,\"\",\"\"]}");
        NEED(n > 0 && (size_t)n < sizeof(step));
        n = snprintf(events, sizeof(events), "[\"begin\",1,0,0,1,0],%s%s[\"ok\",1,0,0,0,0],",
                     runs ? FIRST : "", force ? REPEAT : "");
        NEED(n > 0 && (size_t)n < sizeof(events));
    }
    n = snprintf(answer, sizeof(answer), "{\"schema\":\"kiln-build-v1\"," POLICY
                 ",\"status\":\"Exit\",\"starts\":%u,\"executed\":%s,\"hit\":%s,"
                 "\"steps\":[{\"slot\":0,\"status\":\"Exit\",\"starts\":1,\"decision\":%s,"
                 "\"process\":{\"Exit\":[7,\"\",\"\"]}},%s," BLOCK(3) "],"
                 "\"peak\":1,\"child_peak\":1,\"visits\":\"%s\",\"events\":["
                 "[\"begin\",0,0,0,1,0],[\"own\",0,0,1,1,1],[\"start\",0,0,1,1,1],"
                 "[\"exit\",0,0,1,1,0],[\"fail\",0,0,0,0,0],%s[\"block\",3,null,0,0,0]]}\n",
                 1 + runs, runs ? "[0,1]" : "[0]", hit && keep ? "[1]" : "[]",
                 force ? FORCED : NONE, step, keep ? "+0+1-1" : "+0", events);
    NEED(n > 0 && (size_t)n < sizeof(answer));
    check_reply(force ? both : keep ? cont : stop, 1, answer, "");
    starts += 1 + runs;
    NEED(faccessat(root, "output/obj/a.o", F_OK, 0) && errno == ENOENT);
    NEED(faccessat(root, "output/obj/b.o", F_OK, 0) && errno == ENOENT);
    if (keep || warm)
        exact_file(root, "output/obj/c.o", "B", 1);
    else
        NEED(faccessat(root, "output/obj/c.o", F_OK, 0) && errno == ENOENT);
}

static void during_setup(char *program)
{
    check_reply(ARGS(ROOT, "dry-run", path, "policy"), 0,
                "{\"schema\":\"kiln-dry-v1\"," POLICY
                ",\"hit\":[],\"will-run\":[0,1],\"may-run\":[3],\"blocked\":[],\"faults\":[]}\n", "");
    ++predictions;
    check_reply(ARGS(program, "--db", db, "--root", workspace,
                     "build", "--events", path, "policy"), 130,
                "{\"schema\":\"kiln-build-v1\"," POLICY
                ",\"status\":\"Interrupted\",\"starts\":0,\"executed\":[],\"hit\":[],"
                "\"steps\":[{\"slot\":0,\"status\":\"Interrupted\",\"starts\":0,"
                "\"decision\":" NONE ",\"process\":null}," BLOCK(1) "," BLOCK(3) "],"
                "\"peak\":1,\"child_peak\":1,\"visits\":\"+0\",\"events\":["
                "[\"begin\",0,0,0,1,0],[\"own\",0,0,1,1,1],[\"exit\",0,0,1,1,0],"
                "[\"fail\",0,0,0,0,0],[\"block\",1,null,0,0,0],[\"block\",3,null,0,0,0]]}\n", "");
    NEED(faccessat(root, "output/.kiln/work.0", F_OK, 0) && errno == ENOENT);
    NEED(faccessat(root, "output/obj/a.o", F_OK, 0) && errno == ENOENT);
}

int main(int argc, char **argv)
{
#ifdef S10_NATIVE
    NEED(argc == 3 && argv[2][0] == '/');
    --argc;
#endif
    NEED(argc == 2);
    root = test_tree(argv[1]);
#ifdef S10_NATIVE
    open_home(argv[2]);
#endif
    combine(db, sizeof(db), workspace, "code.db");
    combine(path, sizeof(path), workspace, "s7/Policies.kiln");
    NEED(!mkdirat(root, "replies", 0700));
    logdir = openat(root, "replies", O_DIRECTORY | O_RDONLY | O_CLOEXEC);
    NEED(logdir >= 0);
    fixture();
    invalid();
    NEED(exact == 37);
    check_reply(ARGS(ROOT, "dry-run", path, "policy"), 0,
                "{\"schema\":\"kiln-dry-v1\"," POLICY
                ",\"hit\":[],\"will-run\":[0,1],\"may-run\":[3],\"blocked\":[],\"faults\":[]}\n", "");
    ++predictions;
    check_reply(ARGS("build/before", "--db", db, "--root", workspace,
                     "build", "--events", path, "policy"), 130,
                "{\"schema\":\"kiln-build-v1\"," POLICY
                ",\"status\":\"Interrupted\",\"starts\":0,\"executed\":[],\"hit\":[],"
                "\"steps\":[" BLOCK(0) "," BLOCK(1) "," BLOCK(3) "],"
                "\"peak\":0,\"child_peak\":0,\"visits\":\"\",\"events\":["
                "[\"block\",0,null,0,0,0],[\"block\",1,null,0,0,0],[\"block\",3,null,0,0,0]]}\n", "");
    no_state();
    queries();
    damaged_journal();
    check_reply(ARGS(ROOT, "dry-run", path, "policy"), 0,
                "{\"schema\":\"kiln-dry-v1\"," POLICY
                ",\"hit\":[],\"will-run\":[0,1],\"may-run\":[3],\"blocked\":[],\"faults\":[]}\n", "");
    ++predictions;
    check_reply(ARGS("build/prelaunch", "--db", db, "--root", workspace,
                     "build", "--events", path, "policy"), 130,
                "{\"schema\":\"kiln-build-v1\"," POLICY
                ",\"status\":\"Interrupted\",\"starts\":0,\"executed\":[],\"hit\":[],"
                "\"steps\":[{\"slot\":0,\"status\":\"Interrupted\",\"starts\":0,"
                "\"decision\":" NONE ",\"process\":null}," BLOCK(1) "," BLOCK(3) "],"
                "\"peak\":1,\"child_peak\":0,\"visits\":\"+0\",\"events\":["
                "[\"begin\",0,0,0,1,0],[\"fail\",0,0,0,0,0],"
                "[\"block\",1,null,0,0,0],[\"block\",3,null,0,0,0]]}\n", "");
    NEED(faccessat(root, "output/.kiln/work.0", F_OK, 0) && errno == ENOENT);
    NEED(exact == 48 && predictions == 4 && !starts);
    during_setup("build/childsetup");
    during_setup("build/preexec");
    policy(0, 0, 0);
    policy(1, 0, 0);
    policy(1, 0, 1);
    policy(1, 1, 1);
    NEED(exact == 60 && refusals == 28 && predictions == 10 && starts == 7);
#ifdef S10_NATIVE
    NEED(runners == 22 && compilers == 2 && barred == 9 && made() == 2);
    NEED(kept[KEPT_PLAN] == 18 && kept[KEPT_CHECK] == 16 && kept[KEPT_HOOK] == 4);
    NEED(runners + kept[KEPT_PLAN] + kept[KEPT_CHECK] + kept[KEPT_HOOK] == exact);
    NEED(!close(home));
    printf("s10 worker runner: ok (%u runner starts, %u compiler starts, "
           "%u plans refused with no runner; on langc: %u refused plan cases, "
           "%u checks, %u hook builds)\n", runners, compilers, barred,
           kept[KEPT_PLAN], kept[KEPT_CHECK], kept[KEPT_HOOK]);
#endif
    NEED(!close(logdir) && !close(root));
    NEED(waitpid(-1, NULL, WNOHANG) < 0 && errno == ECHILD);
    printf("s7 CLI: ok (%u exact replies, %u checked refusals, 9 usage errors, "
           "%u predictions, %u starts)\n", exact, refusals, predictions, starts);
    return 0;
}
