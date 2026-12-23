#ifndef KILN_TEST_EXEC_H
#define KILN_TEST_EXEC_H

#include <sys/wait.h>

/* Write each observation in the private test tree. Keep both streams
   and require an ordinary exit with exactly the given status. */
static void command(int root, char **argv, const char *out, const char *err, int code)
{
    int status;
    pid_t pid = fork();
    NEED(pid >= 0);
    if (!pid) {
        char *env[] = {NULL};
        int fd = openat(root, out, O_WRONLY | O_CREAT | O_EXCL, 0600);
        int other = openat(root, err, O_WRONLY | O_CREAT | O_EXCL, 0600);
        NEED(fd >= 0 && other >= 0);
        NEED(dup2(fd, 1) == 1 && dup2(other, 2) == 2);
        NEED(!close(fd) && !close(other));
        execve(argv[0], argv, env);
        _exit(127);
    }
    NEED(waitpid(pid, &status, 0) == pid);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != code)
        fprintf(stderr, "%s status %d expected %d, see %s/%s and %s\n",
                argv[0], status, code, workspace, out, err);
    NEED(WIFEXITED(status) && WEXITSTATUS(status) == code);
}

static size_t whole(int root, const char *name, char *dst, size_t size)
{
    int fd = openat(root, name, O_RDONLY | O_NOFOLLOW);
    ssize_t n;
    NEED(fd >= 0 && size > 1);
    n = read(fd, dst, size);
    NEED(n >= 0 && (size_t)n < size && !close(fd));
    dst[n] = 0;
    return n;
}

static void reply(int root, const char *label, char **argv, int code,
                  const char *expected, const char *errors)
{
    char out[128], err[128];
    char actual[65536];
    size_t n;
    NEED(strlen(label) + 5 <= sizeof(out));
    snprintf(out, sizeof(out), "%s.out", label);
    snprintf(err, sizeof(err), "%s.err", label);
    command(root, argv, out, err, code);
    n = whole(root, out, actual, sizeof(actual));
    if (n != strlen(expected) || memcmp(actual, expected, n))
        fprintf(stderr, "%s want %.800s got %.800s\n", label, expected, actual);
    NEED(n == strlen(expected) && !memcmp(actual, expected, n));
    exact_file(root, err, errors, strlen(errors));
}

static void combine(char *dst, size_t size, const char *dir, const char *name)
{
    int n = snprintf(dst, size, "%s/%s", dir, name);
    NEED(n > 0 && (size_t)n < size);
}

#endif
