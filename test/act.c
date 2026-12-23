/* Test the same bounded file interpreter used by perform and the runner. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include "../src/fs.h"
#include "files.h"

static int root;
static BuildAct request;
static FsReply reply;
static unsigned char block[ACT_BYTES + 1];

static void expect_effect(ActKind kind, unsigned count, FsCode expected)
{
    request.kind = kind;
    request.count = count;
    request.loc = kind == ACT_WRITE || kind == ACT_REMOVE ?
               request.rule.outputs[0] : request.rule.cmd.args[0].loc;
    file_effect(root, &request, &reply);
    NEED(reply.code == expected);
    if (expected != FS_OK)
        NEED(!reply.count);
}

static void source(const char *name)
{
    request.rule.cmd.args[0].loc = path_of(name, 1);
}

static FsCode fail_after_prefix(int fd, void *reason)
{
    NEED(write(fd, "X", 1) == 1);
    return fs_error(*(int *)reason);
}

static void atomic_file(void)
{
    static const int err[] = {ENOSPC, EACCES, EIO};
    static const FsCode want[] = {FS_SPACE, FS_PERMISSION, FS_IO};
    const char *dst = "output/obj/result";
    unsigned i;
    request.rule.count = 1;
    request.rule.outputs[0] = path_of("obj/result", 0);
    expect_effect(ACT_REMOVE, 0, FS_NOT_FOUND);
    expect_effect(ACT_WRITE, 0, FS_OK);
    exact_file(root, dst, "", 0);
    NEED(!linkat(root, dst, root, "saved", 0));
    memcpy(request.bytes, block, ACT_BYTES);
    expect_effect(ACT_WRITE, ACT_BYTES, FS_OK);
    exact_file(root, dst, block, ACT_BYTES);
    exact_file(root, "saved", "", 0);
    expect_effect(ACT_WRITE, ACT_BYTES + 1, FS_OVER);
    for (i = 0; i < 3; ++i) {
        int fault = err[i];
        NEED(fs_atomic(root, dst, 0600, fail_after_prefix, &fault) == want[i]);
        exact_file(root, dst, block, ACT_BYTES);
    }
    request.loc = path_of("obj/other", 0);
    file_effect(root, &request, &reply);
    NEED(reply.code == FS_PERMISSION);
    expect_effect(ACT_REMOVE, 0, FS_OK);
    expect_effect(ACT_REMOVE, 0, FS_NOT_FOUND);
    NEED(!symlinkat("../../source/src/input", root, dst));
    expect_effect(ACT_WRITE, 1, FS_OUTSIDE);
    expect_effect(ACT_REMOVE, 0, FS_OUTSIDE);
    request.rule.outputs[0] = path_of(".kiln/result", 0);
    expect_effect(ACT_WRITE, 0, FS_OUTSIDE);
    request.rule.outputs[0] = path_of("obj/../escape", 0);
    expect_effect(ACT_WRITE, 0, FS_OUTSIDE);
}

static void read_files(void)
{
    int fd;
    unsigned i;
    char hash[65];
    request.rule.cmd.argc = 1;
    request.rule.cmd.args[0].kind = ARG_READ;
    source("src/input");
    expect_effect(ACT_READ, 1, FS_NOT_FOUND);
    put_bytes(root, "source/src/input", "", 0);
    expect_effect(ACT_READ, 0, FS_OK);
    NEED(!reply.count);
    for (i = 0; i <= ACT_BYTES; ++i)
        block[i] = (unsigned char)(i * 13);
    put_bytes(root, "source/src/input", block, ACT_BYTES);
    expect_effect(ACT_READ, 0, FS_OVER);
    expect_effect(ACT_READ, ACT_BYTES - 1, FS_OVER);
    expect_effect(ACT_READ, ACT_BYTES, FS_OK);
    NEED(reply.count == ACT_BYTES && !memcmp(reply.data.bytes, block, ACT_BYTES));
    expect_effect(ACT_DIGEST, 0, FS_OK);
    sha3_256(hash, block, ACT_BYTES);
    NEED(!strcmp(reply.data.digest.hex, hash));
    put_bytes(root, "source/src/input", block, sizeof(block));
    expect_effect(ACT_READ, ACT_BYTES, FS_OVER);
    expect_effect(ACT_LIST, 1, FS_NOT_DIR);
    request.loc = path_of("src/no", 1);
    file_effect(root, &request, &reply);
    NEED(reply.code == FS_PERMISSION);
    NEED(!mkfifoat(root, "source/src/pipe", 0600));
    source("src/pipe");
    expect_effect(ACT_DIGEST, 0, FS_IO);
    NEED(!symlinkat("src", root, "source/link"));
    source("link/input");
    expect_effect(ACT_READ, 1, FS_OUTSIDE);
    source("src/large");
    fd = openat(root, "source/src/large", O_RDWR | O_CREAT, 0600);
    NEED(fd >= 0 && !ftruncate(fd, ACT_FILE));
    expect_effect(ACT_DIGEST, 0, FS_OK);
    NEED(strlen(reply.data.digest.hex) == 64);
    NEED(!ftruncate(fd, ACT_FILE + 1) && !close(fd));
    expect_effect(ACT_DIGEST, 0, FS_OVER);
    NEED(!unlinkat(root, "source/src/large", 0));
}

static void list_files(void)
{
    unsigned i;
    char name[64];
    source("src/includes");
    NEED(!mkdirat(root, "source/src/includes", 0700));
    expect_effect(ACT_LIST, 0, FS_OK);
    NEED(!reply.count);
    for (i = ACT_NAMES; i; --i) {
        snprintf(name, sizeof(name), "source/src/includes/f%03u", i);
        put_bytes(root, name, "", 0);
    }
    expect_effect(ACT_LIST, ACT_NAMES - 1, FS_OVER);
    expect_effect(ACT_LIST, ACT_NAMES, FS_OK);
    NEED(reply.count == ACT_NAMES);
    for (i = 0; i < ACT_NAMES; ++i) {
        snprintf(name, sizeof(name), "f%03u", i + 1);
        NEED(!strcmp(reply.data.names[i], name));
    }
    put_bytes(root, "source/src/includes/extra", "", 0);
    expect_effect(ACT_LIST, ACT_NAMES, FS_OVER);
}

static void logical_paths(void)
{
    char path[FS_PATH];
    Location l = path_of("abcdefghijklmnop/a", 1);
    memset(l.path + BUILD_NAME + 1, 'x', BUILD_TEXT);
    l.path[BUILD_PATH] = 0;
    NEED(fs_location(&l, path) == FS_OK && strlen(path) == 7 + BUILD_PATH);
    l = path_of("src/a/b/c/d/e/f/g/h", 1);
    NEED(fs_location(&l, path) == FS_OK);
    l = path_of("src/a/b/c/d/e/f/g/h/i", 1);
    NEED(fs_location(&l, path) == FS_OUTSIDE);
    l = path_of("src/./a", 1);
    NEED(fs_location(&l, path) == FS_OUTSIDE);
    l = path_of("abcdefghijklmnopq/a", 0);
    NEED(fs_location(&l, path) == FS_OUTSIDE);
    l = path_of("obj/x", 2);
    NEED(fs_location(&l, path) == FS_OUTSIDE);
    l = path_of(".KiLn/inside", 0);
    NEED(fs_location(&l, path) == FS_OUTSIDE);
    l = path_of("src/duplicate//slash", 1);
    NEED(fs_location(&l, path) == FS_OUTSIDE);
    l = path_of("src/no space", 1);
    NEED(fs_location(&l, path) == FS_OUTSIDE);
}

/* Name bounds count bytes, independently of the entry count. A host
   can reject an oversized name before it reaches the directory. */
static void name_limits(void)
{
    char file[257], path[FS_PATH + 1];
    int dir, fd;
    unsigned i;
    source("src/names");
    NEED(fs_directory(root, "source/src/names", 1, &dir) == FS_OK);
    memset(file, 'a', 255);
    file[255] = 0;
    put_bytes(dir, file, "", 0);
    expect_effect(ACT_LIST, 1, FS_OK);
    NEED(reply.count == 1 && !strcmp(reply.data.names[0], file));
    for (i = 0; i < 256; i += 2) {
        file[i] = (char)0xcf;
        file[i+1] = (char)0x80;
    }
    file[256] = 0;
    fd = openat(dir, file, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) {
        NEED(errno == ENAMETOOLONG);
        puts("s6 names: ok (255 bytes, host refused 256)");
    } else {
        NEED(!close(fd));
        expect_effect(ACT_LIST, 2, FS_OVER);
        puts("s6 names: ok (255 bytes, 256 gave Over)");
    }
    NEED(!close(dir));
    memset(path, 'x', 511);
    path[255] = '/';
    path[511] = 0;
    NEED(fs_directory(root, path, 1, &dir) == FS_OK);
    NEED(!close(dir));
    path[254] = '/';
    path[255] = 'x';
    path[256] = '/';
    path[511] = 'x';
    path[512] = 0;
    NEED(fs_directory(root, path, 1, &dir) == FS_OUTSIDE);
    strcpy(path, "top");
    for (i = 1; i < 32; ++i)
        strcat(path, "/z");
    NEED(fs_directory(root, path, 1, &dir) == FS_OK);
    NEED(!close(dir));
    strcat(path, "/z");
    NEED(fs_directory(root, path, 1, &dir) == FS_OUTSIDE);
    puts("s6 host paths: ok (511 bytes, 32 components, both next values refused)");
}

static void streamed_vectors(void)
{
    unsigned char bytes[200];
    unsigned n;
    memset(bytes, 0xa3, sizeof(bytes));
    for (n = 0; n <= sizeof(bytes); ++n) {
        Sha3 state = {0};
        char hash[65];
        sha3_feed(&state, bytes, n);
        sha3_feed(&state, bytes + n, sizeof(bytes) - n);
        sha3_finish(&state, hash);
        NEED(!strcmp(hash, "79f38adec5c20307a98ef76e8324afbfd46cfd81b22e3973c65fa1bd9de31787"));
    }
}

int main(int argc, char **argv)
{
    NEED(argc == 2);
    root = test_tree(argv[1]);
    logical_paths();
    streamed_vectors();
    read_files();
    list_files();
    name_limits();
    atomic_file();
    exact_file(root, "source/src/input", block, sizeof(block));
    NEED(!close(root));
    puts("s6 files: ok (201 SHA3 splits, read/write 65535, list 255, digest 67108864)");
    puts("s6 faults: ok (6 FsErr arms, injected ENOSPC EACCES EIO after one byte)");
    return 0;
}
