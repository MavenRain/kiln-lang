/* Confirm that a real checked action builds the compiler. Do not
   make the test process part of the action. Use the Makefile list
   for both the input package and a verbose tool input inventory. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include "domain.h"
#include "exec.h"
#include <limits.h>

enum { MAX_HOST = 1024, UNITS = 47, HEADERS = 16 };
static int root, repo;
static char *source_dir, tool[PATH_MAX], compiler[PATH_MAX], target[PATH_MAX];
static char units[PACK_FILES][PATH_MAX], host[MAX_HOST][PATH_MAX];
static unsigned seen[PACK_FILES], count, host_count;
static Digest files[PACK_FILES], outside[MAX_HOST], image, make_digest, packed;
static char *const package = "source/src/units.kp";

static void locate(const char *name)
{
    char list[32768], path[PATH_MAX], *p;
    const char *env = getenv("PATH");
    if (strchr(name, '/')) {
        NEED(realpath(name, tool));
        return;
    }
    NEED(env && strlen(env) < sizeof(list));
    strcpy(list, env);
    for (p = strtok(list, ":"); p; p = strtok(NULL, ":")) {
        combine(path, sizeof(path), p, name);
        if (!access(path, X_OK)) {
            NEED(realpath(path, tool));
            return;
        }
    }
    NEED(0);
}

static Digest fingerprint(const char *file)
{
    int fd = open(file, O_RDONLY);
    unsigned char block[ACT_BLOCK];
    ssize_t n;
    Sha3 state = {0};
    Digest result;
    NEED(fd >= 0);
    while ((n = read(fd, block, sizeof(block))) > 0)
        sha3_feed(&state, block, (size_t)n);
    NEED(n == 0 && !close(fd));
    sha3_finish(&state, result.hex);
    return result;
}

static int duplicate(const char *name)
{
    unsigned i;
    for (i = 0; i < count; ++i) {
        if (!strcmp(name, units[i])) {
            seen[i] = 1;
            return 1;
        }
    }
    for (i = 0; i < host_count; ++i)
        if (!strcmp(name, host[i]))
            return 1;
    return 0;
}

static void inventory(const char *file, FILE *manifest)
{
    char line[PATH_MAX + 100];
    FILE *f = fdopen(openat(root, file, O_RDONLY), "r");
    NEED(f);
    while (fgets(line, sizeof(line), f)) {
        char *p;
        if (strncmp(line, "-> ", 3) && strncmp(line, "=> ", 3))
            continue;
        p = line + 3;
        while (*p == ' ')
            ++p;
        NEED(strchr(p, '\n'));
        p[strcspn(p, "\r\n")] = 0;
        if (duplicate(p))
            continue;
        NEED(*p == '/' && strlen(p) < PATH_MAX && host_count < MAX_HOST);
        NEED(strncmp(p, source_dir, strlen(source_dir)) || p[strlen(source_dir)] != '/');
        strcpy(host[host_count], p);
        outside[host_count] = fingerprint(p);
        NEED(fprintf(manifest, "%s  %s\n", outside[host_count].hex, p) > 0);
        ++host_count;
    }
    NEED(!ferror(f) && !fclose(f));
}

static void collect(char **names)
{
    unsigned i;
    int n = 0, sqlite = 0, runtime = 0;
    char *args[PACK_FILES + 10], probe[PATH_MAX];
    FILE *manifest;
    combine(probe, sizeof(probe), workspace, "probe");
    args[n++] = tool;
    args[n++] = "-vv";
    args[n++] = "-std=c99";
    args[n++] = "-Wall";
    args[n++] = "-Werror";
    args[n++] = "-o";
    args[n++] = probe;
    for (i = 0; i < count; ++i) {
        const char *suffix = strrchr(names[i], '.');
        NEED(!strncmp(names[i], "src/", 4) && !strchr(names[i] + 4, '/'));
        NEED(suffix && !strcmp(suffix, i < UNITS ? ".c" : ".h"));
        combine(units[i], sizeof(units[i]), source_dir, names[i]);
        files[i] = fingerprint(units[i]);
        if (i < UNITS)
            args[n++] = units[i];
    }
    args[n++] = "-lsqlite3";
    args[n] = NULL;
    command(root, args, "probe.out", "probe.err", 0);
    manifest = fdopen(openat(root, "host.inputs", O_CREAT | O_EXCL | O_WRONLY, 0600), "w");
    NEED(manifest);
    inventory("probe.out", manifest);
    inventory("probe.err", manifest);
    NEED(!fclose(manifest));
    for (i = 0; i < count; ++i)
        NEED(seen[i]);
    for (i = 0; i < host_count; ++i) {
        sqlite |= strstr(host[i], "libsqlite3") != NULL;
        runtime |= strstr(host[i], "libtcc1") != NULL;
    }
    NEED(sqlite && runtime);
}

static void stable(void)
{
    unsigned i;
    NEED(!strcmp(fingerprint(tool).hex, image.hex));
    for (i = 0; i < count; ++i)
        NEED(!strcmp(fingerprint(units[i]).hex, files[i].hex));
    for (i = 0; i < host_count; ++i)
        NEED(!strcmp(fingerprint(host[i]).hex, outside[i].hex));
}

static void member(int fd, int from, const char *path, const char *name, unsigned kind)
{
    unsigned char header[6], block[ACT_BLOCK];
    unsigned i, left;
    int in = openat(from, path, O_RDONLY | O_NOFOLLOW);
    struct stat st;
    NEED(in >= 0 && !fstat(in, &st) && S_ISREG(st.st_mode));
    NEED(st.st_size >= 0 && st.st_size <= ACT_FILE && strlen(name) <= BUILD_TEXT);
    left = (unsigned)st.st_size;
    header[0] = kind;
    header[1] = strlen(name);
    for (i = 0; i < 4; ++i)
        header[i + 2] = (unsigned char)(left >> (8 * i));
    NEED(fs_bytes(fd, header, sizeof(header)) == FS_OK);
    NEED(fs_bytes(fd, name, strlen(name)) == FS_OK);
    while (left) {
        ssize_t n = read(in, block, left > sizeof(block) ? sizeof(block) : left);
        NEED(n > 0 && fs_bytes(fd, block, n) == FS_OK);
        left -= n;
    }
    NEED(!read(in, block, 1) && !close(in));
}

static void assemble(char **names)
{
    char text[8192], *marker, dir[PATH_MAX], *leaf;
    unsigned i;
    int from, fd = openat(root, package, O_WRONLY | O_CREAT | O_EXCL, 0600);
    NEED(fd >= 0 && fs_bytes(fd, "KILNPK1\n", 8) == FS_OK);
    for (i = 0; i < count; ++i)
        member(fd, repo, names[i], names[i] + 4, i < UNITS);
    member(fd, root, "host.inputs", "host.inputs", 0);
    NEED(!close(fd) && fs_digest(root, package, &packed) == FS_OK);
    strcpy(dir, tool);
    leaf = strrchr(dir, '/');
    NEED(leaf);
    *leaf++ = 0;
    from = open(dir, O_RDONLY | O_DIRECTORY);
    NEED(from >= 0 && fs_copy(from, leaf, root, "bin/tools/tcc", 0700, &image) == FS_OK);
    NEED(!close(from));
    whole(repo, "test/s7/Compiler.kiln", text, sizeof(text));
    marker = strstr(text, "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
    NEED(marker);
    memcpy(marker, image.hex, 64);
    put_bytes(root, "Compiler.kiln", text, strlen(text));
    combine(target, sizeof(target), workspace, "Compiler.kiln");
    combine(compiler, sizeof(compiler), source_dir, "build/langc");
    NEED(fs_digest(repo, "build/langc", &make_digest) == FS_OK);
}

#define OBLIGATIONS "\"reused\":0,\"obligations\":[" \
    "{\"name\":\"Compiler.imageAndCommand\",\"kind\":\"law\",\"ok\":true}," \
    "{\"name\":\"Compiler.orderedReads\",\"kind\":\"law\",\"ok\":true}," \
    "{\"name\":\"Compiler.selected\",\"kind\":\"test\",\"ok\":true}],\"diagnostics\":[]}\n"

static void replay_target(void)
{
    char db[PATH_MAX], view[PATH_MAX], check[2048];
    const char *added = "{\"ok\":true,\"checked\":13,\"known\":0," OBLIGATIONS;
    const char *known = "{\"ok\":true,\"checked\":0,\"known\":13," OBLIGATIONS;
    char plan[1024];
    const char *format = "{\"schema\":\"kiln-plan-v1\",\"target\":\"langc\","
                       "\"capacity\":{\"rules\":1,\"workers\":1},\"workers\":1,"
                       "\"slots\":[[\"%s\",0]],\"actions\":[{\"key\":0,\"rank\":0,"
                       "\"tool\":\"/tools/tcc\",\"inputs\":[\"src/units.kp\"],"
                       "\"outputs\":[\"obj/langc\"],\"needs\":[]}],\"batches\":[[0]]}\n";
    char *add[] = {compiler, "--db", db, "add", target, NULL};
    char *update[] = {compiler, "--db", db, "update", target, NULL};
    char *export[] = {compiler, "--db", db, "export", view, NULL};
    char *static_plan[] = {compiler, "--db", db, "plan", target, "langc", NULL};
    char *verify[] = {compiler, "--db", db, "check", "--json", target, NULL};
    char *impact[] = {compiler, "--db", db, "--root", workspace, "impact",
                      target, "langc", "source/src/units.kp", NULL};
    Digest before, after;
    combine(db, sizeof(db), workspace, "code.db");
    combine(view, sizeof(view), workspace, "view");
    reply(root, "add", add, 0, added, "");
    reply(root, "replay", update, 0, known, "");
    NEED(fs_digest(root, "code.db", &before) == FS_OK);
    snprintf(plan, sizeof(plan), format, "compiler");
    reply(root, "plan", static_plan, 0, plan, "");
    reply(root, "export", export, 0, "{\"ok\":true,\"modules\":1,\"pins\":0}\n", "");
    NEED(fs_digest(root, "code.db", &after) == FS_OK && !strcmp(before.hex, after.hex));
    combine(db, sizeof(db), workspace, "copy.db");
    combine(target, sizeof(target), view, "Compiler.kiln");
    reply(root, "copy-add", add, 0, added, "");
    reply(root, "copy-replay", update, 0, known, "");
    NEED(fs_digest(root, "copy.db", &before) == FS_OK);
    snprintf(plan, sizeof(plan), format, "Compiler.compiler");
    reply(root, "copy-plan", static_plan, 0, plan, "");
    whole(repo, "test/s7/Compiler.expected", check, sizeof(check));
    reply(root, "copy-check", verify, 0, check, "");
    reply(root, "impact", impact, 0,
          "{\"schema\":\"kiln-impact-v1\",\"target\":\"langc\","
          "\"location\":\"source/src/units.kp\",\"slots\":[[\"Compiler.compiler\",0]],\"reachable\":[0]}\n", "");
    NEED(fs_digest(root, "copy.db", &after) == FS_OK && !strcmp(before.hex, after.hex));
    NEED(faccessat(root, "output/.kiln", F_OK, 0) && errno == ENOENT);
    puts("s7 store: ok (9 commands, 13 definitions, 2 laws and 1 test before and after export)");
}

static Digest expected_key(void)
{
    BuildGraph g = {0};
    BuildRule *r = &g.rule[0];
    BuildIssue issue;
    Prediction p;
    static ModelInput in;
    static ModelResult result;
    Digest key;
    g.capacity = g.count = g.workers = g.worker_cap = 1;
    action(r, image, "-std=c99");
    strcpy(r->cmd.tool.path, "/tools/tcc");
    r->cmd.seconds = 120;
    r->cmd.stdout_cap = r->cmd.stderr_cap = ACT_BYTES;
    argument(r, ARG_LITERAL, "-Wall", 0);
    argument(r, ARG_LITERAL, "-Werror", 0);
    argument(r, ARG_LITERAL, "-o", 0);
    argument(r, ARG_WRITE, "obj/langc", 0);
    argument(r, ARG_PACK, "src/units.kp", 1);
    argument(r, ARG_LITERAL, "-lsqlite3", 0);
    NEED(build_graph(&g, &issue) == BUILD_OK);
    NEED(model_predict(&g, &in, &p) && p.blocked == 1 && !p.will);
    in.count = 1;
    in.source[0].loc = r->cmd.args[5].loc;
    in.source[0].digest = packed;
    in.outcome[0].status = SUCCESS;
    in.outcome[0].count = 1;
    in.outcome[0].writes[0].loc = r->outputs[0];
    in.outcome[0].writes[0].digest = make_digest;
    NEED(model_predict(&g, &in, &p) && p.will == 1 && !p.blocked);
    NEED(model_run(&g, &in, "+0-0", &result) && result.executed == 1);
    NEED(result.store.entry[0].inputs == 1 && result.finished == 1);
    NEED(!strcmp(result.store.entry[0].reads[0].digest.hex, packed.hex));
    key = result.store.entry[0].key;
    in.prior = result.store;
    NEED(model_predict(&g, &in, &p) && p.hit == 1);
    NEED(model_run(&g, &in, "+0-0", &result) && result.hits == 1 && !result.executed);
    sha3_256(in.source[0].digest.hex, "change", 6);
    NEED(model_predict(&g, &in, &p) && p.will == 1);
    NEED(model_run(&g, &in, "+0-0", &result) && result.executed == 1);
    NEED(result.reason[0].kind == SOURCE_CHANGED);
    NEED(strcmp(result.store.entry[0].key.hex, key.hex));
    return key;
}

static void compare_binary(void)
{
    int a = openat(repo, "build/langc", O_RDONLY);
    int b = openat(root, "output/obj/langc", O_RDONLY | O_NOFOLLOW);
    unsigned char old[16384], next[16384];
    size_t total = 0;
    Digest actual;
    NEED(a >= 0 && b >= 0);
    for (;;) {
        ssize_t n = read(a, old, sizeof(old)), m = read(b, next, sizeof(next)), i;
        NEED(n >= 0 && n == m);
        if (!n)
            break;
        for (i = 0; i < n; ++i)
            if (old[i] != next[i]) {
                fprintf(stderr, "binary offset %lu expected %u got %u\n",
                        (unsigned long)(total + i), old[i], next[i]);
                NEED(0);
            }
        total += n;
    }
    NEED(!close(a) && !close(b) && total);
    NEED(fs_digest(root, "output/obj/langc", &actual) == FS_OK);
    NEED(!strcmp(actual.hex, make_digest.hex));
    printf("s7 bytes: %lu sha3-256 %s\n", (unsigned long)total, actual.hex);
}

static void build(int warm, Digest key)
{
    char dry[1024], answer[4096], decision[128];
    char *predict[] = {compiler, "--root", workspace, "dry-run", target, "langc", NULL};
    char *invoke[] = {compiler, "--root", workspace, "build", "--events", target, "langc", NULL};
    const char *slots = warm ? "\"target\":\"langc\",\"slots\":[[\"compiler\",0]]" :
                        "\"target\":\"langc\",\"slots\":[[\"Compiler.compiler\",0]]";
    const char *exec = warm ? "[]" : "[0]", *hit = warm ? "[0]" : "[]";
    int n;
    n = snprintf(dry, sizeof(dry), "{\"schema\":\"kiln-dry-v1\",%s,"
                 "\"hit\":%s,\"will-run\":%s,\"may-run\":[],\"blocked\":[],\"faults\":[]}\n",
                 slots, hit, exec);
    NEED(n > 0 && (size_t)n < sizeof(dry));
    reply(root, warm ? "warm-dry" : "cold-dry", predict, 0, dry, "");
    if (!warm)
        NEED(faccessat(root, "output/.kiln", F_OK, 0) && errno == ENOENT);
    if (warm)
        snprintf(decision, sizeof(decision), "{\"Hit\":\"%s\"}", key.hex);
    else
        strcpy(decision, "{\"Miss\":{\"reason\":\"NoEntry\"}}");
    n = snprintf(answer, sizeof(answer), "{\"schema\":\"kiln-build-v1\",%s,"
                 "\"status\":\"Ok\",\"starts\":%u,\"executed\":%s,\"hit\":%s,"
                 "\"steps\":[{\"slot\":0,\"status\":\"Ok\",\"starts\":%u,"
                 "\"decision\":%s,\"key\":\"%s\",\"outputs\":[[\"output/obj/langc\",\"%s\"]],"
                 "\"process\":%s}],\"peak\":1,\"child_peak\":%u,\"visits\":\"+0-0\","
                 "\"events\":[[\"begin\",0,0,0,1,0],%s[\"ok\",0,0,0,0,0]]}\n",
                 slots, !warm, exec, hit, !warm, decision, key.hex, make_digest.hex,
                 warm ? "null" : "{\"Exit\":[0,\"\",\"\"]}", !warm, warm ? "" :
                 "[\"own\",0,0,1,1,1],[\"start\",0,0,1,1,1],[\"exit\",0,0,1,1,0],");
    NEED(n > 0 && (size_t)n < sizeof(answer));
    reply(root, warm ? "warm" : "cold", invoke, 0, answer, "");
    compare_binary();
    stable();
}

int main(int argc, char **argv)
{
    char check[2048], location[PATH_MAX], version[1024];
    char *test[] = {compiler, "check", "--json", target, NULL};
    char *boot[] = {location, "--version", NULL};
    Digest key;
    NEED(argc == 4 + UNITS + HEADERS && argc - 4 < PACK_FILES);
    count = argc - 4;
    source_dir = realpath(argv[1], NULL);
    NEED(source_dir && strlen(source_dir) < PATH_MAX);
    repo = open(source_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    NEED(repo >= 0);
    root = test_tree(argv[2]);
    printf("s7 self tree %s\n", workspace);
    fflush(stdout);
    locate(argv[3]);
    image = fingerprint(tool);
    collect(argv + 4);
    assemble(argv + 4);
    printf("s7 inputs: %u units, %u headers, %u observed host files\n", UNITS, HEADERS, host_count);
    printf("s7 tool %s package %s\n", image.hex, packed.hex);
    whole(repo, "test/s7/Compiler.expected", check, sizeof(check));
    reply(root, "checked", test, 0, check, "");
    replay_target();
    key = expected_key();
    stable();
    build(0, key);
    /* The unqualified original must hit the exported rule's key. */
    combine(target, sizeof(target), workspace, "Compiler.kiln");
    build(1, key);
    NEED(fs_copy(root, "output/obj/langc", root, "langc", 0700, &make_digest) == FS_OK);
    combine(location, sizeof(location), workspace, "langc");
    strcpy(version, "kiln-lang 0.0.0 (S0 stub)\n");
    reply(root, "version", boot, 0, version, "");
    NEED(!close(root) && !close(repo));
    free(source_dir);
    puts("s7 self: ok (2 predictions, 1 compiler start, 1 hit, 2 byte comparisons, 1 boot)");
    return 0;
}
