/* A real consumer of one response file. Only the runner unpacks it. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include "domain.h"
#include <sys/wait.h>

static BuildGraph graph;
static LiveRun dry, result, cold;
static volatile sig_atomic_t stop;
static RunOptions options;
static unsigned char data[16384];
static unsigned length, cases, starts;
static int root;

static int consume(int argc, char **argv)
{
    char line[512];
    struct stat st;
    FILE *file;
    if (argc != 4 || strcmp(argv[1], "@kiln.rsp"))
        return 9;
    file = fopen("kiln.rsp", "rb");
    NEED(file && fgets(line, sizeof(line), file) && !strcmp(line, "src/a.c\n"));
    NEED(fgets(line, sizeof(line), file) && !strcmp(line, "src/b.c\n"));
    NEED(!fgets(line, sizeof(line), file) && !ferror(file) && !fclose(file));
    NEED(!stat("src/a.c", &st) && (st.st_mode & 0777) == 0400);
    NEED(!stat("kiln.rsp", &st) && (st.st_mode & 0777) == 0400);
    exact_file(AT_FDCWD, "src/a.c", "A", 1);
    exact_file(AT_FDCWD, "src/b.c", "B", 1);
    exact_file(AT_FDCWD, "src/a.h", "H", 1);
    put_bytes(AT_FDCWD, argv[3], "AB", 2);
    if (!strcmp(argv[2], "erase"))
        NEED(!unlink("src/a.h"));
    if (!strcmp(argv[2], "edit")) {
        NEED(!unlink("kiln.rsp"));
        put_bytes(AT_FDCWD, "kiln.rsp", "src/a.c\n", 8);
        NEED(!chmod("kiln.rsp", 0400));
    }
    if (!strcmp(argv[2], "more"))
        put_bytes(AT_FDCWD, "src/leak", "x", 1);
    return 0;
}

static void entry(unsigned tag, const char *name, char byte)
{
    unsigned n = strlen(name);
    NEED(length + n + 7 <= sizeof(data));
    data[length++] = tag;
    data[length++] = n;
    data[length++] = 1;
    memset(data + length, 0, 3);
    length += 3;
    memcpy(data + length, name, n);
    length += n;
    data[length++] = byte;
}

static void normal(void)
{
    memcpy(data, "KILNPK1\n", 8);
    length = 8;
    entry(1, "a.c", 'A');
    entry(0, "a.h", 'H');
    entry(1, "b.c", 'B');
}

static void check_package(const char *mode, ActionStatus expected, FsCode file, unsigned issued)
{
    BuildTree tree;
    BuildIssue issue;
    ActionRecord no;
    strcpy(graph.rule[0].cmd.args[1].loc.path, mode);
    NEED(build_graph(&graph, &issue) == BUILD_OK);
    put_bytes(root, "source/src/units", data, length);
    NEED(tree_open(&tree, workspace, TREE_QUERY) == FS_OK);
    predict_files(&tree, &graph, &options, &dry);
    NEED(!dry.starts && !dry.executed);
    if (expected == RUN_FILE)
        NEED(dry.prediction.blocked == 1 && dry.step[0].error == file);
    else
        NEED(dry.prediction.will == !!issued && dry.prediction.hit == !issued);
    tree_close(&tree);
    NEED(tree_open(&tree, workspace, TREE_BUILD) == FS_OK);
    execute_files(&tree, &graph, &options, &result);
    bounds(&graph, &dry.prediction, &result);
    NEED(result.status == expected && result.starts == issued && result.error == file);
    NEED(result.done == (expected == RUN_OK));
    if (expected != RUN_OK) {
        NEED(!live_outputs(&graph, &result, 0));
        if (issued)
            NEED(!cache_find(&tree, &result.step[0].row, &no));
    }
    NEED(faccessat(tree.state, "work.0", F_OK, 0) && errno == ENOENT);
    NEED(faccessat(tree.state, "work.8", F_OK, 0) && errno == ENOENT);
    tree_close(&tree);
    exact_file(root, "output/obj/out", "AB", 2);
    NEED(waitpid(-1, NULL, WNOHANG) < 0 && errno == ECHILD);
    ++cases;
    starts += issued;
}

int main(int argc, char **argv)
{
    char path[4096], *leaf, name[65];
    int here;
    unsigned i;
    Digest image;
    if (argc == 4)
        return consume(argc, argv);
    NEED(argc == 2 && realpath(argv[0], path));
    root = test_tree(argv[1]);
    leaf = strrchr(path, '/');
    NEED(leaf);
    *leaf++ = 0;
    here = open(path, O_RDONLY | O_DIRECTORY);
    NEED(here >= 0 && fs_digest(here, leaf, &image) == FS_OK);
    NEED(fs_copy(here, leaf, root, "bin/tools/cc", 0700, &image) == FS_OK);
    NEED(!close(here));
    graph.count = graph.capacity = graph.workers = graph.worker_cap = 1;
    options.stop = &stop;
    action(graph.rule, image, "");
    graph.rule[0].cmd.argc = 0;
    argument(graph.rule, ARG_PACK, "src/units", 1);
    argument(graph.rule, ARG_LITERAL, "ok", 0);
    argument(graph.rule, ARG_WRITE, "obj/out", 0);
    normal();
    options.repeat = 1;
    check_package("ok", RUN_OK, FS_OK, 2);
    cold = result;
    options.repeat = 0;
    check_package("ok", RUN_OK, FS_OK, 0);
    same_outputs(root, root, &graph, &cold, &result);
    check_package("erase", RUN_CHANGED, FS_OK, 1);
    check_package("edit", RUN_CHANGED, FS_OK, 1);
    check_package("more", RUN_UNDECLARED, FS_OK, 1);
    for (i = 3; i < 64; ++i) {
        snprintf(name, sizeof(name), "file%u", i);
        entry(0, name, 'z');
    }
    check_package("ok", RUN_OK, FS_OK, 1);
    NEED(strcmp(cold.step[0].row.key.hex, result.step[0].row.key.hex));
    entry(0, "another", 'x');
    check_package("ok", RUN_FILE, FS_OVER, 0);
    normal();
    memset(name, 'q', 63);
    name[63] = 0;
    entry(0, name, 'z');
    check_package("ok", RUN_OK, FS_OK, 1);
    normal();
    name[63] = 'q';
    name[64] = 0;
    entry(0, name, 'z');
    check_package("ok", RUN_FILE, FS_OVER, 0);
    for (i = 0; i < 7; ++i) {
        static const char *const bad[] = {"a.c", "A.C", "../x", "/x", "-x", "x/y", ""};
        normal();
        entry(0, bad[i], 'x');
        check_package("ok", RUN_FILE, FS_IO, 0);
    }
    normal();
    --length;
    check_package("ok", RUN_FILE, FS_IO, 0);
    normal();
    data[8] = 2;
    check_package("ok", RUN_FILE, FS_IO, 0);
    normal();
    data[0] = 'Z';
    check_package("ok", RUN_FILE, FS_IO, 0);
    normal();
    length = 8;
    check_package("ok", RUN_FILE, FS_IO, 0);
    entry(0, "header", 'H');
    check_package("ok", RUN_FILE, FS_IO, 0);
    normal();
    check_package("ok", RUN_OK, FS_OK, 0);
    same_outputs(root, root, &graph, &cold, &result);
    NEED(cases == 22 && starts == 7);
    NEED(!close(root));
    printf("s7 packages: ok (%u predictions and runs, %u starts, 64 entries, 63 bytes)\n",
           cases, starts);
    return 0;
}
