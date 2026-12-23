/* Inject a complete staged tree at the publication boundary. No child
   runs here. Keep these checks separate from the process counts. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include "../src/runtime.h"
#include "files.h"

static ActionJob job;
static BuildRule rule;
static ActionRecord row;
static char names[BUILD_ARGS][BUILD_PATH + 1];
static char manifest[MANIFEST_BYTES + 2];
static const char *const deps = "wd/output/obj/work/kiln.deps";
static unsigned cases;

static void contents(unsigned length, ActionStatus want)
{
    NEED(fs_store(job.fd, deps, manifest, length) == FS_OK);
    NEED(stage_result(&job, &rule, &row) == want);
    ++cases;
}

static void file_name(unsigned i, char *dir)
{
    size_t n;
    strcpy(names[i], "abcdefghijklmnop/");
    n = strlen(names[i]);
    memset(names[i] + n, 'a' + i, BUILD_TEXT);
    names[i][n + BUILD_TEXT] = 0;
    NEED(strlen(names[i]) == BUILD_PATH);
    snprintf(dir, FS_PATH, "in/source/%s", names[i]);
}

static void full_list(int reverse)
{
    unsigned i;
    for (i = 0; i < BUILD_ARGS; ++i) {
        unsigned pos = i * (BUILD_PATH + 1);
        unsigned index = reverse ? BUILD_ARGS - 1 - i : i;
        memcpy(manifest + pos, names[index], BUILD_PATH);
        manifest[pos + BUILD_PATH] = '\n';
    }
}

static void setup(const char *base)
{
    unsigned i;
    int dir;
    job.fd = test_tree(base);
    job.proc.result.tag = PROC_EXIT;
    rule.cmd.cwd = path_of("obj/work", 0);
    rule.cmd.argc = BUILD_ARGS;
    strcpy(rule.cmd.tool.path, "/tools/cc");
    sha3_256(rule.cmd.tool.digest.hex, "cc", 2);
    rule.count = 1;
    rule.outputs[0] = path_of("obj/out", 0);
    NEED(fs_directory(job.fd, "stage", 1, &dir) == FS_OK);
    NEED(!close(job.fd));
    job.fd = dir;
    for (i = 0; i < BUILD_ARGS; ++i) {
        char path[FS_PATH];
        file_name(i, path);
        rule.cmd.args[i].kind = ARG_DISCOVER;
        rule.cmd.args[i].loc = path_of(names[i], 1);
        NEED(fs_store(dir, path, "x", 1) == FS_OK);
        NEED(!fchmodat(dir, path, 0400, 0));
    }
    key_fields(&rule, &row);
    row.available = row.candidates;
    NEED(row.available == 65535);
    for (i = 0; i < BUILD_ARGS; ++i)
        sha3_256(row.reads[i].digest.hex, "x", 1);
    NEED(fs_store(dir, "out/output/obj/out", "yes", 3) == FS_OK);
}

int main(int argc, char **argv)
{
    Digest key;
    NEED(argc == 2);
    setup(argv[1]);
    full_list(0);
    NEED(MANIFEST_BYTES == 1296);
    contents(MANIFEST_BYTES, RUN_OK);
    NEED(row.found == 65535 && key_finish(&row));
    key = row.key;
    full_list(1);
    contents(MANIFEST_BYTES, RUN_OK);
    NEED(row.found == 65535 && key_finish(&row) && !strcmp(row.key.hex, key.hex));
    manifest[MANIFEST_BYTES] = 'a';
    contents(MANIFEST_BYTES + 1, RUN_DISCOVERY);
    contents(MANIFEST_BYTES - 1, RUN_DISCOVERY);
    memcpy(manifest, manifest + BUILD_PATH + 1, BUILD_PATH + 1);
    contents(MANIFEST_BYTES, RUN_DISCOVERY);
    full_list(0);
    manifest[BUILD_PATH] = 'x';
    manifest[BUILD_PATH + 1] = '\n';
    contents(BUILD_PATH + 2, RUN_DISCOVERY);
    manifest[0] = '\n';
    contents(1, RUN_DISCOVERY);
    contents(0, RUN_OK);
    NEED(!row.found && key_finish(&row) && strcmp(row.key.hex, key.hex));
    NEED(!unlinkat(job.fd, deps, 0));
    NEED(stage_result(&job, &rule, &row) == RUN_DISCOVERY);
    ++cases;
    full_list(0);
    contents(BUILD_PATH + 1, RUN_OK);
    NEED(row.found == 1);
    {
        char path[FS_PATH];
        unsigned used = 15 * (BUILD_PATH + 1);
        file_name(15, path);
        NEED(!unlinkat(job.fd, path, 0));
        row.reads[15].loc = rule.cmd.args[15].loc = path_of("src/a", 1);
        NEED(fs_store(job.fd, "in/source/src/a", "x", 1) == FS_OK);
        NEED(!fchmodat(job.fd, "in/source/src/a", 0400, 0));
        memcpy(manifest + used, "src/a\nsrc/a\n", 12);
        contents(used + 6, RUN_OK);
        NEED(row.found == 65535);
        contents(used + 12, RUN_DISCOVERY);
    }
    NEED(!symlinkat("out", job.fd, "out/output/obj/extra"));
    NEED(stage_result(&job, &rule, &row) == RUN_UNDECLARED);
    NEED(!unlinkat(job.fd, "out/output/obj/extra", 0));
    NEED(!linkat(job.fd, "out/output/obj/out", job.fd, "link", 0));
    NEED(stage_result(&job, &rule, &row) == RUN_UNDECLARED);
    NEED(!unlinkat(job.fd, "link", 0));
    NEED(!close(job.fd));
    printf("s6 manifest: ok (%u injected cases, 16 names of 80 bytes, 1296 bytes, 2 link refusals)\n",
           cases);
    return 0;
}
