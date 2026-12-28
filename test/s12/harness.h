/* Helpers for the tests that start langc with session files. A helper gives
   1, or it gives 0 and keeps the first reason in `fault`. The caller selects
   the effect. No helper stops the program, so each case has a result. */
#ifndef KILN_S12_HARNESS_H
#define KILN_S12_HARNESS_H

#include "../../src/sha3.h"
#include "directory.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { S12_PATH = 1024, S12_FILE_CAP = 16777216 };

typedef struct {
    unsigned char *p;
    size_t n;
} Blob;

static char fault[512];

static int setup_fault(const char *what, const char *name)
{
    if (!fault[0])
        snprintf(fault, sizeof(fault), "%s: %.200s (errno %d)", what, name, errno);
    return 0;
}

static void blob_free(Blob *b)
{
    free(b->p);
    b->p = NULL;
    b->n = 0;
}

static int blob_grow(Blob *b, size_t n)
{
    unsigned char *q;
    if (n > S12_FILE_CAP || b->n > S12_FILE_CAP - n)
        return setup_fault("too many bytes", "blob");
    q = realloc(b->p, b->n + n + 1);
    if (!q)
        return setup_fault("no memory", "blob");
    b->p = q;
    return 1;
}

static int blob_add(Blob *b, const void *p, size_t n)
{
    if (!blob_grow(b, n))
        return 0;
    if (n)
        memcpy(b->p + b->n, p, n);
    b->n += n;
    return 1;
}

static int blob_fill(Blob *b, unsigned byte, size_t n)
{
    if (!blob_grow(b, n))
        return 0;
    memset(b->p + b->n, (int)byte, n);
    b->n += n;
    return 1;
}

static int blob_same(const Blob *a, const Blob *b)
{
    return a->n == b->n && (!a->n || !memcmp(a->p, b->p, a->n));
}

static int path_join(char *out, size_t size, const char *dir, const char *name)
{
    int n = snprintf(out, size, "%s/%s", dir, name);
    return n > 0 && (size_t)n < size ? 1 : setup_fault("path too long", name);
}

/* Read a complete regular file. Never wait for a writer of a pipe. */
static int file_read(int dir, const char *name, Blob *out)
{
    struct stat st;
    unsigned char *p = NULL;
    ssize_t got = 1;
    size_t n = 0, size = 0;
    int ok, fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return setup_fault("cannot open", name);
    ok = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size >= 0 && st.st_size <= S12_FILE_CAP;
    if (ok) {
        size = (size_t)st.st_size;
        p = malloc(size + 1);
        ok = p != NULL;
    }
    while (ok && got > 0 && n <= size) {
        got = read(fd, p + n, size + 1 - n);
        n += got > 0 ? (size_t)got : 0;
    }
    ok = !close(fd) && ok && got >= 0 && n == size;
    if (!ok) {
        free(p);
        return setup_fault("cannot read", name);
    }
    blob_free(out);
    out->p = p;
    out->n = n;
    return 1;
}

/* Make a new file. An old file with this name is a fault. */
static int file_make(int dir, const char *name, const Blob *b, unsigned mode)
{
    size_t done = 0;
    ssize_t k = 1;
    int ok, fd = openat(dir, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        return setup_fault("cannot make", name);
    while (done < b->n && k > 0) {
        k = write(fd, b->p + done, b->n - done);
        done += k > 0 ? (size_t)k : 0;
    }
    ok = done == b->n && !fchmod(fd, (mode_t)mode);
    ok = !close(fd) && ok;
    return ok ? 1 : setup_fault("cannot write", name);
}

/* Remove one entry that the test made. An absent entry is correct. */
static int entry_remove(int dir, const char *name)
{
    struct stat st;
    if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW))
        return errno == ENOENT;
    return !unlinkat(dir, name, S_ISDIR(st.st_mode) ? AT_REMOVEDIR : 0);
}

static unsigned hex_digit(int c)
{
    const char *digits = "0123456789abcdef";
    const char *at = c ? strchr(digits, c) : NULL;
    return at ? (unsigned)(at - digits) : 16;
}

static void digest_of(const void *p, size_t n, unsigned char out[32])
{
    char hex[65];
    unsigned i;
    sha3_256(hex, n ? p : "", n);
    for (i = 0; i < 32; ++i)
        out[i] = (unsigned char)(hex_digit(hex[2*i])*16 + hex_digit(hex[2*i + 1]));
}

/* W(X): the proof file of the statement X with a false proof of one byte. */
static int wrap_proof(const Blob *x, Blob *out)
{
    static const unsigned char head[12] = "KILNPRF1\1\0\0";
    static const unsigned char tail[5] = {1, 0, 0, 0, 0};
    unsigned char digest[32];
    digest_of(x->p, x->n, digest);
    return blob_add(out, head, sizeof(head)) && blob_add(out, digest, sizeof(digest))
        && blob_add(out, tail, sizeof(tail));
}

static int text_add(Blob *b, const char *text)
{
    return blob_add(b, text, strlen(text));
}

/* Add the base64 of some bytes: the standard alphabet, with padding. */
static int base64_add(Blob *out, const Blob *b)
{
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t i;
    if (b->n > S12_FILE_CAP || !blob_grow(out, (b->n + 2)/3*4))
        return 0;
    for (i = 0; i < b->n; i += 3) {
        size_t left = b->n - i;
        unsigned word = (unsigned)b->p[i] << 16 | (left > 1 ? (unsigned)b->p[i + 1] << 8 : 0)
                      | (left > 2 ? b->p[i + 2] : 0);
        unsigned char *q = out->p + out->n;
        q[0] = (unsigned char)digits[word >> 18];
        q[1] = (unsigned char)digits[word >> 12 & 63];
        q[2] = (unsigned char)(left > 1 ? digits[word >> 6 & 63] : '=');
        q[3] = (unsigned char)(left > 2 ? digits[word & 63] : '=');
        out->n += 4;
    }
    return 1;
}

/* The members of `_meta` in a request of version 2026-07-28. */
#define MCP_META "\"io.modelcontextprotocol/protocolVersion\":\"2026-07-28\"," \
                 "\"io.modelcontextprotocol/clientCapabilities\":{}"

/* Add one call of the MCP tool `verify`, with no LF. The id is a JSON token. The
   statement and the proof are the texts between the quotes. */
static int call_line(Blob *out, const char *id, const Blob *statement, const Blob *proof)
{
    return text_add(out, "{\"jsonrpc\":\"2.0\",\"id\":") && text_add(out, id)
        && text_add(out, ",\"method\":\"tools/call\",\"params\":{\"_meta\":{" MCP_META "},"
                         "\"name\":\"verify\",\"arguments\":{\"statement\":\"")
        && blob_add(out, statement->p, statement->n) && text_add(out, "\",\"proof\":\"")
        && blob_add(out, proof->p, proof->n) && text_add(out, "\"}}}");
}

/* The reply line of a refusal. Without a detail the field is null. */
static int refusal_line(Blob *out, const char *code, const char *detail)
{
    char line[512];
    const char *quote = detail ? "\"" : "";
    int n = snprintf(line, sizeof(line),
                     "{\"schema\":\"kiln-verify-v1\",\"result\":\"Refused\","
                     "\"code\":\"%s\",\"detail\":%s%s%s}\n",
                     code, quote, detail ? detail : "null", quote);
    return n > 0 && (size_t)n < sizeof(line) ? blob_add(out, line, (size_t)n)
                                             : setup_fault("line too long", code);
}

typedef struct {
    int code;   /* the exit, or -1 */
    int signal; /* 0 after an ordinary exit */
    int late;   /* the time limit passed and the test stopped the command */
    Blob out, err;
} Outcome;

static void outcome_free(Outcome *r)
{
    blob_free(&r->out);
    blob_free(&r->err);
}

static long elapsed_ms(const struct timespec *from)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (long)(now.tv_sec - from->tv_sec)*1000 + (long)(now.tv_nsec - from->tv_nsec)/1000000;
}

/* The child gets no environment. It has its own process group, so the time
   limit also stops its children. */
static void command_child(int dir, char **argv, const char *in, const char *out, const char *err)
{
    char *env[] = {NULL};
    int x = in ? openat(dir, in, O_RDONLY) : open("/dev/null", O_RDONLY);
    int y = openat(dir, out, O_WRONLY | O_CREAT | O_EXCL, 0600);
    int z = openat(dir, err, O_WRONLY | O_CREAT | O_EXCL, 0600);
    setpgid(0, 0);
    if (x < 3 || y < 3 || z < 3 || dup2(x, 0) != 0 || dup2(y, 1) != 1 || dup2(z, 2) != 2)
        _exit(126);
    if (close(x) || close(y) || close(z))
        _exit(126);
    execve(argv[0], argv, env);
    _exit(127);
}

/* Run one command. The input is a file in dir, or nothing. The two streams
   go through new files in dir, which this function removes again. */
static int command_run(int dir, char **argv, const char *in, const char *label,
                       unsigned limit_ms, Outcome *r)
{
    char out[128], err[128];
    struct timespec from, nap = {0, 2000000};
    int status = 0, ok;
    pid_t pid, got = 0;
    memset(r, 0, sizeof(*r));
    if (strlen(label) + 5 > sizeof(out))
        return setup_fault("label too long", label);
    snprintf(out, sizeof(out), "%s.out", label);
    snprintf(err, sizeof(err), "%s.err", label);
    clock_gettime(CLOCK_MONOTONIC, &from);
    pid = fork();
    if (pid < 0)
        return setup_fault("cannot fork", label);
    if (!pid)
        command_child(dir, argv, in, out, err);
    setpgid(pid, pid);
    while (!got) {
        got = waitpid(pid, &status, WNOHANG);
        if (got < 0 && errno == EINTR)
            got = 0;
        if (!got && elapsed_ms(&from) > (long)limit_ms) {
            r->late = 1;
            kill(-pid, SIGKILL);
            kill(pid, SIGKILL);
            got = waitpid(pid, &status, 0);
        }
        if (!got)
            nanosleep(&nap, NULL);
    }
    if (got != pid)
        return setup_fault("cannot wait", label);
    r->code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    r->signal = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
    ok = r->code == 126 || r->code == 127 ? setup_fault("the command did not start", argv[0]) : 1;
    ok = file_read(dir, out, &r->out) && file_read(dir, err, &r->err) && ok;
    ok = entry_remove(dir, out) && entry_remove(dir, err) && ok;
    return ok;
}

typedef struct {
    const char *name;
    const Blob *bytes;
    unsigned mode; /* the permission bits */
} DirFile;

static int dir_file_same(int dir, const DirFile *want, char *why, size_t size)
{
    struct stat st;
    Blob now = {NULL, 0};
    int hidden = !(want->mode & 0400), ok;
    if (fstatat(dir, want->name, &st, AT_SYMLINK_NOFOLLOW) || !S_ISREG(st.st_mode)) {
        snprintf(why, size, "%.80s is not a regular file", want->name);
        return 0;
    }
    if ((unsigned)(st.st_mode & 07777) != want->mode) {
        snprintf(why, size, "%.80s has mode %o, want %o", want->name,
                 (unsigned)(st.st_mode & 07777), want->mode);
        return 0;
    }
    ok = !hidden || !fchmodat(dir, want->name, (mode_t)(want->mode | 0400), 0);
    ok = ok && file_read(dir, want->name, &now);
    if (hidden)
        ok = !fchmodat(dir, want->name, (mode_t)want->mode, 0) && ok;
    ok = ok && blob_same(&now, want->bytes);
    if (!ok)
        snprintf(why, size, "the bytes of %.80s differ", want->name);
    blob_free(&now);
    return ok;
}

/* The directory has exactly the given files, with these bytes and modes. */
static int dir_same(const char *path, const DirFile *want, unsigned count, char *why, size_t size)
{
    DIR *d = opendir(path);
    const char *name;
    unsigned found = 0, i;
    int ok = 1, listed = 1;
    if (!d) {
        snprintf(why, size, "cannot open the directory (errno %d)", errno);
        return 0;
    }
    while (ok && (name = next_name(d, &listed))) {
        for (i = 0; i < count && strcmp(want[i].name, name); ++i) {
        }
        ok = i < count;
        found += ok ? 1 : 0;
        if (!ok)
            snprintf(why, size, "unexpected file %.100s", name);
    }
    if (!listed) {
        snprintf(why, size, "cannot read the directory (errno %d)", errno);
        ok = 0;
    }
    if (ok && found != count) {
        snprintf(why, size, "%u files, want %u", found, count);
        ok = 0;
    }
    for (i = 0; ok && i < count; ++i)
        ok = dir_file_same(dirfd(d), want + i, why, size);
    if (closedir(d) && ok) {
        snprintf(why, size, "cannot close the directory (errno %d)", errno);
        ok = 0;
    }
    return ok;
}

static int path_absent(const char *path)
{
    struct stat st;
    return lstat(path, &st) && errno == ENOENT;
}

#endif
