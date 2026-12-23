#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include "../src/runtime.h"
#include "files.h"

#include <sys/wait.h>

static BuildTree tree;
static BuildRule rule;
static ActionRecord row;
static ActionJob job;
static volatile sig_atomic_t stop;

static void probe(const char *mode, ActionStatus want)
{
    ActionStatus status;
    Digest hash;
    strcpy(rule.cmd.args[0].loc.path, mode);
    NEED(stage_start(&tree, &job, 0, &rule, &row) == RUN_OK);
    proc_finish(&job.proc, &stop);
    NEED(job.proc.started && !job.proc.pid);
    status = stage_result(&job, &rule, &row);
    NEED(status == want);
    if (status == RUN_OK) {
        sha3_256(hash.hex, "seed", 4);
        NEED(!strcmp(row.outputs[0].digest.hex, hash.hex));
        exact_file(job.fd, "out/output/obj/file", "seed", 4);
    }
    NEED(stage_close(&tree, &job) == FS_OK);
    NEED(faccessat(tree.state, "work.0", F_OK, 0) && errno == ENOENT);
    NEED(faccessat(tree.root, "output/obj/file", F_OK, 0) && errno == ENOENT);
    exact_file(tree.root, "source/src/x", "seed#comment", 12);
}

static void root_limit(void)
{
    BuildTree probe;
    char path[ROOT_BYTES + 2];
    char *prefix = realpath(workspace, NULL);
    size_t n;
    NEED(prefix && strlen(prefix) + 2 < ROOT_BYTES);
    strcpy(path, prefix);
    free(prefix);
    n = strlen(path);
    while (n < ROOT_BYTES) {
        size_t part = ROOT_BYTES - n;
        if (part > 200)
            part = 180;
        path[n] = '/';
        memset(path + n + 1, 'x', part - 1);
        n += part;
        path[n] = 0;
        NEED(!mkdir(path, 0700));
    }
    NEED(tree_open(&probe, path, TREE_QUERY) == FS_OK && strlen(probe.base) == ROOT_BYTES);
    tree_close(&probe);
    strcat(path, "x");
    NEED(!mkdir(path, 0700));
    NEED(tree_open(&probe, path, TREE_QUERY) == FS_OUTSIDE);
}

static void cleanup_limits(void)
{
    unsigned i, files;
    job.fd = -1;
    strcpy(job.stage, "work.15");
    for (files = 4095; files <= 4096; ++files) {
        int dir;
        NEED(fs_directory(tree.state, job.stage, 1, &dir) == FS_OK);
        for (i = 0; i < files; ++i) {
            char name[24];
            snprintf(name, sizeof(name), "f%u", i);
            put_bytes(dir, name, "", 0);
        }
        NEED(!close(dir));
        /* Include the directory itself in the visit count. */
        NEED(stage_close(&tree, &job) == (files == 4095 ? FS_OK : FS_OVER));
        if (files == 4096)
            NEED(stage_close(&tree, &job) == FS_OK);
        NEED(faccessat(tree.state, job.stage, F_OK, 0) && errno == ENOENT);
    }
    puts("s6 cleanup: ok (4096 visits, 4097 stopped, retry removed the rest)");
}

int main(int argc, char **argv)
{
    int root, here;
    Digest hash;
    NEED(argc == 2);
    root = test_tree(argv[1]);
    root_limit();
    here = open(".", O_RDONLY | O_DIRECTORY);
    NEED(here >= 0 && fs_digest(here, "build/test-tool", &hash) == FS_OK);
    NEED(fs_copy(here, "build/test-tool", root, "bin/tools/cc", 0700, &hash) == FS_OK);
    NEED(!close(here));
    put_bytes(root, "source/src/x", "seed#comment", 12);
    NEED(!close(root));
    NEED(tree_open(&tree, workspace, 1) == FS_OK);
    {
        BuildTree other;
        NEED(tree_open(&other, workspace, TREE_QUERY) == FS_IO);
        NEED(tree_open(&other, workspace, TREE_BUILD) == FS_IO);
    }
    rule.cmd.tool.digest = hash;
    strcpy(rule.cmd.tool.path, "/tools/cc");
    rule.cmd.seconds = 2;
    rule.cmd.stdout_cap = rule.cmd.stderr_cap = 256;
    rule.cmd.cwd = path_of("obj/work", 0);
    rule.count = 1;
    rule.outputs[0] = path_of("obj/file", 0);
    rule.cmd.argc = 3;
    rule.cmd.args[0].kind = ARG_LITERAL;
    rule.cmd.args[1].kind = ARG_READ;
    rule.cmd.args[1].loc = path_of("src/x", 1);
    rule.cmd.args[2].kind = ARG_WRITE;
    rule.cmd.args[2].loc = rule.outputs[0];
    row.count = row.inputs = 1;
    row.outputs[0].loc = rule.outputs[0];
    row.reads[0].loc = rule.cmd.args[1].loc;
    row.available = 1;
    row.tool = hash;
    sha3_256(row.reads[0].digest.hex, "seed#comment", 12);
    probe("ok", RUN_OK);
    probe("leak", RUN_UNDECLARED);
    probe("omit", RUN_MISSING);
    probe("fail", RUN_EXIT);
    NEED(job.proc.result.detail == 7);
    NEED(stage_start(&tree, &job, 2 * BUILD_SLOTS, &rule, &row) == RUN_FILE);
    NEED(!job.proc.started && job.fd < 0);
    cleanup_limits();
    NEED(waitpid(-1, NULL, WNOHANG) < 0 && errno == ECHILD);
    tree_close(&tree);
    puts("s6 roots: ok (640 bytes, first excess, exclusive writer, stage limit)");
    puts("s6 staging: ok (4 real starts, private success, extra, omitted, exit 7)");
    return 0;
}
