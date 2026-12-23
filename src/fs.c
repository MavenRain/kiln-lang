/* Root-relative file effects. Hold a directory descriptor at each step.
   A failed stream never replaces an older complete file. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include "fs.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

/* The file runner has one thread. During a long copy let that thread
   drain its children. The callback must not perform file work. */
static void (*watch)(void *);
static void *owner;

void fs_watch(void (*service)(void *), void *context)
{
    watch = service;
    owner = context;
}

void fs_progress(void)
{
    if (watch)
        watch(owner);
}

const char *fs_case(FsCode code)
{
    static const char *const name[] = {
        "Value", "NotFound", "NotPermitted", "NotDirectory", "NoSpace",
        "Io", "OutsideRoot", "Over"
    };
    return name[code];
}

FsCode fs_error(int e)
{
    switch (e) {
    case ENOENT: return FS_NOT_FOUND;
    case EACCES: case EPERM: case EROFS: return FS_PERMISSION;
    case ENOTDIR: return FS_NOT_DIR;
    case ENOSPC: case EDQUOT: return FS_SPACE;
    case ELOOP: return FS_OUTSIDE;
    default: return FS_IO;
    }
}

FsCode fs_location(const Location *loc, char path[FS_PATH])
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-";
    const char *p = loc->path;
    unsigned depth = 0;
    if ((loc->source != 0 && loc->source != 1) ||
        !memchr(p, 0, sizeof(loc->path)) ||
        (!loc->source && !strncasecmp(p, ".kiln/", 6)))
        return FS_OUTSIDE;
    for (;;) {
        size_t n = strspn(p, alphabet);
        if (!n || (n == 1 && *p == '.') || (n == 2 && !memcmp(p, "..", 2)) ||
            depth > BUILD_DEPTH || (p[n] && p[n] != '/'))
            return FS_OUTSIDE;
        if (!depth && (n > BUILD_NAME || !p[n] || strlen(p + n + 1) > BUILD_TEXT))
            return FS_OUTSIDE;
        if (!p[n])
            break;
        ++depth;
        p += n + 1;
    }
    snprintf(path, FS_PATH, "%s/%s", loc->source ? "source" : "output", loc->path);
    return FS_OK;
}

static int relative_path(const char *path)
{
    unsigned depth = 0;
    if (!*path || strlen(path) >= FS_PATH)
        return 0;
    for (;;) {
        const char *end = strchr(path, '/');
        size_t n = end ? (size_t)(end - path) : strlen(path);
        if (++depth > FS_DEPTH || n == 0 || n > 255 ||
            (n == 1 && *path == '.') || (n == 2 && !memcmp(path, "..", 2)))
            return 0;
        if (!end)
            return 1;
        path = end + 1;
    }
}

static FsCode descend(int base, const char *name, int create, int *dir)
{
    struct stat st;
    int child;
    if (create && mkdirat(base, name, 0700) && errno != EEXIST)
        return fs_error(errno);
    if (fstatat(base, name, &st, AT_SYMLINK_NOFOLLOW))
        return fs_error(errno);
    if (S_ISLNK(st.st_mode))
        return FS_OUTSIDE;
    if (!S_ISDIR(st.st_mode))
        return FS_NOT_DIR;
    child = openat(base, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (child < 0)
        return fs_error(errno);
    *dir = child;
    return FS_OK;
}

FsCode fs_directory(int root, const char *path, int create, int *dir)
{
    char buf[FS_PATH], *p;
    int fd;
    if (!relative_path(path))
        return FS_OUTSIDE;
    strcpy(buf, path);
    fd = openat(root, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0)
        return fs_error(errno);
    p = buf;
    for (;;) {
        char *next = strchr(p, '/');
        FsCode code;
        int child;
        if (next)
            *next++ = 0;
        code = descend(fd, p, create, &child);
        close(fd);
        if (code != FS_OK)
            return code;
        if (!next) {
            *dir = child;
            return FS_OK;
        }
        fd = child;
        p = next;
    }
}

/* Validate all components before creating a directory. */
static FsCode parent(int root, const char *path, int create, int *dir, const char **leaf)
{
    const char *slash;
    char buf[FS_PATH];
    if (!relative_path(path))
        return FS_OUTSIDE;
    slash = strrchr(path, '/');
    if (!slash) {
        *leaf = path;
        *dir = openat(root, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        return *dir < 0 ? fs_error(errno) : FS_OK;
    }
    *leaf = slash + 1;
    memcpy(buf, path, (size_t)(slash - path));
    buf[slash - path] = 0;
    return fs_directory(root, buf, create, dir);
}

static FsCode regular(int dir, const char *name)
{
    struct stat st;
    if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW))
        return fs_error(errno);
    if (S_ISLNK(st.st_mode))
        return FS_OUTSIDE;
    return S_ISREG(st.st_mode) ? FS_OK : FS_IO;
}

FsCode fs_file(int root, const char *path, int *fd)
{
    struct stat st;
    const char *name;
    int dir;
    FsCode code = parent(root, path, 0, &dir, &name);
    if (code != FS_OK)
        return code;
    code = regular(dir, name);
    if (code == FS_OK) {
        int f = openat(dir, name, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
        if (f < 0)
            code = fs_error(errno);
        else if (fstat(f, &st) || !S_ISREG(st.st_mode)) {
            close(f);
            code = FS_IO;
        } else {
            *fd = f;
        }
    }
    close(dir);
    return code;
}

FsCode fs_remove(int root, const char *path)
{
    const char *name;
    int dir;
    FsCode code = parent(root, path, 0, &dir, &name);
    if (code != FS_OK)
        return code;
    code = regular(dir, name);
    if (code == FS_OK && unlinkat(dir, name, 0))
        code = fs_error(errno);
    close(dir);
    return code;
}

FsCode fs_bytes(int fd, const void *bytes, size_t length)
{
    const unsigned char *p = bytes;
    while (length) {
        ssize_t n = write(fd, p, length);
        if (n <= 0)
            return n < 0 ? fs_error(errno) : FS_IO;
        length -= (size_t)n;
        p += n;
    }
    return FS_OK;
}

FsCode fs_atomic(int root, const char *path, unsigned mode, FileWriter writer, void *arg)
{
    const char *name;
    int dir, fd = -1;
    unsigned i;
    char temp[64];
    FsCode code = parent(root, path, 1, &dir, &name);
    if (code != FS_OK)
        return code;
    code = regular(dir, name);
    if (code == FS_OK || code == FS_NOT_FOUND) {
        for (i = 0; i < 128; ++i) {
            snprintf(temp, sizeof(temp), ".kiln~%ld.%u", (long)getpid(), i);
            fd = openat(dir, temp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
            if (fd >= 0 || errno != EEXIST)
                break;
        }
        if (fd < 0) {
            code = fs_error(errno);
        } else {
            code = writer(fd, arg);
            if (code == FS_OK && (fchmod(fd, mode) || fsync(fd)))
                code = fs_error(errno);
            if (close(fd) && code == FS_OK)
                code = fs_error(errno);
            if (code == FS_OK && renameat(dir, temp, dir, name))
                code = fs_error(errno);
            if (code != FS_OK)
                unlinkat(dir, temp, 0);
        }
    }
    close(dir);
    return code;
}

typedef struct { const void *bytes; size_t n; } Buffer;

static FsCode fill(int fd, void *arg)
{
    Buffer *b = arg;
    return fs_bytes(fd, b->bytes, b->n);
}

FsCode fs_store(int root, const char *path, const void *bytes, size_t length)
{
    Buffer b = {bytes, length};
    return fs_atomic(root, path, 0600, fill, &b);
}

FsCode fs_read(int root, const char *path, void *bytes, unsigned cap, unsigned *used)
{
    unsigned char *p = bytes, overflow;
    unsigned count = 0;
    int fd;
    FsCode code = fs_file(root, path, &fd);
    *used = 0;
    if (code != FS_OK)
        return code;
    for (;;) {
        unsigned left = cap - count;
        ssize_t n = read(fd, left ? p + count : &overflow, left ? left : 1);
        if (!n)
            break;
        if (n < 0 || !left) {
            code = n < 0 ? fs_error(errno) : FS_OVER;
            break;
        }
        count += (unsigned)n;
    }
    if (close(fd) && code == FS_OK)
        code = FS_IO;
    if (code == FS_OK)
        *used = count;
    return code;
}

static FsCode stream(int input, int output, Digest *digest)
{
    unsigned char block[ACT_BLOCK];
    Sha3 state = {0};
    struct stat st;
    unsigned left = ACT_FILE;
    if (fstat(input, &st))
        return fs_error(errno);
    if (st.st_size > ACT_FILE)
        return FS_OVER;
    for (;;) {
        size_t size = left >= sizeof(block) ? sizeof(block) : left + 1;
        ssize_t n = read(input, block, size);
        FsCode code;
        if (n < 0)
            return fs_error(errno);
        if (!n)
            break;
        if ((unsigned)n > left)
            return FS_OVER;
        left -= (unsigned)n;
        sha3_feed(&state, block, (size_t)n);
        fs_progress();
        if (output >= 0) {
            code = fs_bytes(output, block, n);
            if (code != FS_OK)
                return code;
        }
    }
    sha3_finish(&state, digest->hex);
    return FS_OK;
}

FsCode fs_digest(int root, const char *path, Digest *digest)
{
    int fd;
    FsCode code = fs_file(root, path, &fd);
    if (code != FS_OK)
        return code;
    code = stream(fd, -1, digest);
    if (close(fd) && code == FS_OK)
        code = FS_IO;
    return code;
}

typedef struct { int input; const Digest *expected; } Copy;

static FsCode transfer(int fd, void *arg)
{
    Copy *copy = arg;
    Digest actual;
    FsCode code = stream(copy->input, fd, &actual);
    if (code == FS_OK && strcmp(actual.hex, copy->expected->hex))
        return FS_IO;
    return code;
}

FsCode fs_copy(int from, const char *src, int to, const char *dst, unsigned mode,
               const Digest *expected)
{
    Copy copy;
    FsCode code = fs_file(from, src, &copy.input);
    if (code != FS_OK)
        return code;
    copy.expected = expected;
    code = fs_atomic(to, dst, mode, transfer, &copy);
    close(copy.input);
    return code;
}

static int by_name(const void *x, const void *y)
{
    return strcmp(x, y);
}

static FsCode listing(int root, const char *path, unsigned cap, FsReply *reply)
{
    unsigned n = 0;
    DIR *dir;
    int fd;
    FsCode code = fs_directory(root, path, 0, &fd);
    if (code != FS_OK)
        return code;
    dir = fdopendir(fd);
    if (!dir) {
        code = fs_error(errno);
        close(fd);
        return code;
    }
    for (;;) {
        struct dirent *p;
        errno = 0;
        p = readdir(dir);
        if (!p) {
            if (errno)
                code = fs_error(errno);
            break;
        }
        if (!strcmp(p->d_name, ".") || !strcmp(p->d_name, ".."))
            continue;
        if (n == cap || strlen(p->d_name) > 255) {
            code = FS_OVER;
            break;
        }
        strcpy(reply->data.names[n++], p->d_name);
    }
    if (closedir(dir) && code == FS_OK)
        code = FS_IO;
    if (code == FS_OK) {
        qsort(reply->data.names, n, sizeof(reply->data.names[0]), by_name);
        reply->count = n;
    }
    return code;
}

void file_effect(int root, const BuildAct *a, FsReply *r)
{
    char path[FS_PATH];
    r->count = 0;
    r->code = FS_PERMISSION;
    if (!build_permits(&a->rule, a->kind, &a->loc))
        return;
    r->code = fs_location(&a->loc, path);
    if (r->code != FS_OK)
        return;
    if (a->count > ACT_BYTES || (a->kind == ACT_LIST && a->count > ACT_NAMES)) {
        r->code = FS_OVER;
        return;
    }
    switch (a->kind) {
    case ACT_READ: r->code = fs_read(root, path, r->data.bytes, a->count, &r->count); break;
    case ACT_DIGEST: r->code = fs_digest(root, path, &r->data.digest); break;
    case ACT_LIST: r->code = listing(root, path, a->count, r); break;
    case ACT_WRITE: r->code = fs_store(root, path, a->bytes, a->count); break;
    case ACT_REMOVE: r->code = fs_remove(root, path); break;
    case ACT_SPAWN: r->code = FS_PERMISSION; break;
    }
}
