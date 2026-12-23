#ifndef KILN_TEST_FILES_H
#define KILN_TEST_FILES_H

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define NEED(x) do { if (!(x)) { \
    fprintf(stderr, "%s line %u: %s (errno %d)\n", __FILE__, __LINE__, #x, errno); \
    exit(1); \
} } while (0)

static char workspace[1024];

static int test_tree(const char *base)
{
    int root;
    int n = snprintf(workspace, sizeof(workspace), "%s/kiln-test.XXXXXX", base);
    NEED(n > 0 && (size_t)n < sizeof(workspace) && mkdtemp(workspace));
    root = open(workspace, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    NEED(root >= 0);
    NEED(!mkdirat(root, "source", 0700));
    NEED(!mkdirat(root, "source/src", 0700));
    NEED(!mkdirat(root, "output", 0700));
    NEED(!mkdirat(root, "output/obj", 0700));
    NEED(!mkdirat(root, "bin", 0700));
    NEED(!mkdirat(root, "bin/tools", 0700));
    return root;
}

static void put_bytes(int root, const char *path, const void *p, size_t n)
{
    int fd = openat(root, path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    NEED(fd >= 0);
    NEED(write(fd, p, n) == (ssize_t)n);
    NEED(!close(fd));
}

static void exact_file(int root, const char *path, const void *p, size_t n)
{
    unsigned char *bytes = malloc(n + 1);
    int fd = openat(root, path, O_RDONLY | O_NOFOLLOW);
    NEED(bytes && fd >= 0);
    NEED(read(fd, bytes, n + 1) == (ssize_t)n);
    NEED(!memcmp(bytes, p, n));
    NEED(!close(fd));
    free(bytes);
}

static Location path_of(const char *path, int source)
{
    Location loc = {0};
    NEED(strlen(path) <= BUILD_PATH);
    strcpy(loc.path, path);
    loc.source = source;
    return loc;
}

#endif
