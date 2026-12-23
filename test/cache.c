#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include "../src/runtime.h"
#include "files.h"

#include <sys/wait.h>

static BuildTree tree;
static BuildRule rule;
static ActionRecord initial, found, next;
static volatile sig_atomic_t stop;
static unsigned cut;

static void interrupt_at(unsigned step)
{
    if (step == cut)
        raise(SIGKILL);
}

static void stop_first(unsigned step)
{
    if (step == 1)
        stop = 1;
}

static void crash(unsigned step)
{
    int status;
    pid_t child;
    cut = step;
    child = fork();
    NEED(child >= 0);
    if (!child) {
        cache_install(&tree, &next, 1, &stop, interrupt_at);
        _exit(112);
    }
    NEED(waitpid(child, &status, 0) == child);
    NEED(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
    tree_close(&tree);
    NEED(tree_open(&tree, workspace, 0) == FS_OK);
}

static void candidate(ActionRecord *record, const char *left, const char *right)
{
    ActionJob job = {0};
    const char *data[] = {left, right};
    unsigned i;
    key_fields(&rule, record);
    NEED(key_finish(record));
    job.fd = tree.root;
    for (i = 0; i < 2; ++i) {
        char path[80];
        snprintf(path, sizeof(path), "out/output/obj/%u", i);
        NEED(fs_store(tree.root, path, data[i], strlen(data[i])) == FS_OK);
        sha3_256(record->outputs[i].digest.hex, data[i], strlen(data[i]));
    }
    NEED(cache_upload(&tree, &job, record) == FS_OK);
}

static void pair_files(const char *a, const char *b)
{
    exact_file(tree.root, "output/obj/0", a, strlen(a));
    exact_file(tree.root, "output/obj/1", b, strlen(b));
}

static void recover(void)
{
    tree_close(&tree);
    NEED(tree_open(&tree, workspace, 1) == FS_OK);
    NEED(cache_recover(&tree) == FS_OK);
    NEED(cache_recover(&tree) == FS_OK);
    NEED(faccessat(tree.state, "pending", F_OK, 0) && errno == ENOENT);
    NEED(faccessat(tree.state, "committed", F_OK, 0) && errno == ENOENT);
    NEED(faccessat(tree.state, "backup.0", F_OK, 0) && errno == ENOENT);
    NEED(faccessat(tree.state, "backup.1", F_OK, 0) && errno == ENOENT);
}

int main(int argc, char **argv)
{
    char path[128];
    int root;
    NEED(argc == 2);
    root = test_tree(argv[1]);
    NEED(tree_open(&tree, workspace, 0) == FS_OK && tree.state < 0);
    tree_close(&tree);
    NEED(faccessat(root, "output/.kiln", F_OK, 0) && errno == ENOENT);
    NEED(!close(root));
    NEED(tree_open(&tree, workspace, 1) == FS_OK);
    rule.cmd.tool.deterministic = 1;
    strcpy(rule.cmd.tool.path, "/tools/cc");
    rule.cmd.cwd = path_of("obj/work", 0);
    sha3_256(rule.cmd.tool.digest.hex, "cc", 2);
    rule.cmd.seconds = 1;
    rule.count = 2;
    rule.outputs[0] = path_of("obj/0", 0);
    rule.outputs[1] = path_of("obj/1", 0);
    candidate(&initial, "old left", "old right");
    NEED(cache_install(&tree, &initial, 1, &stop, stop_first) == FS_IO);
    NEED(stop);
    stop = 0;
    NEED(faccessat(tree.root, "output/obj/0", F_OK, 0) && errno == ENOENT);
    NEED(faccessat(tree.root, "output/obj/1", F_OK, 0) && errno == ENOENT);
    NEED(faccessat(tree.state, "pending", F_OK, 0) && errno == ENOENT);
    NEED(!cache_find(&tree, &initial, &found));
    NEED(cache_install(&tree, &initial, 1, &stop, NULL) == FS_OK);
    NEED(cache_find(&tree, &initial, &found));
    NEED(cache_last(&tree, &initial, &found) && !strcmp(initial.key.hex, found.key.hex));
    pair_files("old left", "old right");
    ++rule.cmd.seconds;
    candidate(&next, "left", "right");
    crash(1);
    pair_files("left", "old right");
    NEED(!cache_find(&tree, &next, &found));
    NEED(cache_find(&tree, &initial, &found));
    NEED(cache_last(&tree, &next, &found) && !strcmp(initial.key.hex, found.key.hex));
    recover();
    pair_files("old left", "old right");
    crash(2);
    pair_files("left", "right");
    NEED(!cache_find(&tree, &next, &found));
    recover();
    pair_files("old left", "old right");
    crash(3);
    pair_files("left", "right");
    NEED(cache_find(&tree, &next, &found));
    NEED(cache_last(&tree, &initial, &found) && !strcmp(next.key.hex, found.key.hex));
    recover();
    NEED(cache_find(&tree, &initial, &found) && cache_find(&tree, &next, &found));
    put_bytes(tree.root, "output/obj/0", "changed", 7);
    NEED(!unlinkat(tree.root, "output/obj/1", 0));
    NEED(cache_install(&tree, &next, 1, &stop, NULL) == FS_OK);
    pair_files("left", "right");
    snprintf(path, sizeof(path), "content/%s", next.outputs[0].digest.hex);
    put_bytes(tree.state, path, "gone", 4);
    NEED(!cache_find(&tree, &next, &found));
    NEED(cache_find(&tree, &initial, &found));
    snprintf(path, sizeof(path), "actions/%s", initial.key.hex);
    put_bytes(tree.state, path, "broken", 6);
    NEED(!cache_find(&tree, &initial, &found));
    pair_files("left", "right");
    {
        char invalid[8193] = {0};
        put_bytes(tree.state, "pending", invalid, 8192);
        NEED(cache_inspect(&tree) == FS_IO);
        exact_file(tree.state, "pending", invalid, 8192);
        put_bytes(tree.state, "pending", invalid, 8193);
        NEED(cache_inspect(&tree) == FS_OVER);
        exact_file(tree.state, "pending", invalid, 8193);
        NEED(!unlinkat(tree.state, "pending", 0));
        NEED(cache_inspect(&tree) == FS_OK);
        pair_files("left", "right");
    }
    puts("s6 record limit: ok (8192 bytes checked and refused, 8193 over cap)");
    tree_close(&tree);
    puts("s6 recovery: ok (1 stop, 3 SIGKILL cuts, rollback, committed replay, repair, 2 damaged entries)");
    return 0;
}
