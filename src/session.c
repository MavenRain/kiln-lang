#define _POSIX_C_SOURCE 200809L
#include "database.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Open without waiting for a pipe writer. Check the open descriptor
   before reading from it. The extra byte distinguishes an exact fit. */
int read_regular(const char *path, char *data, size_t *length)
{
    struct stat st;
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    int error;
    FILE *in;
    if (fd < 0)
        return 0;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || !(in = fdopen(fd, "rb"))) {
        close(fd);
        return 0;
    }
    *length = fread(data, 1, MAX_BYTES + 1, in);
    error = ferror(in);
    return !fclose(in) && !error;
}

struct Allocation {
    Allocation *next;
    union { void *ptr; long double number; } align;
};

void failed_file(Session *s)
{
    Diagnostic *d;
    s->root->error = s->file->error;
    d = &s->root->error;
    if (d->name.len) {
        memcpy(s->root->error_name, d->name.data, d->name.len);
        d->name.data = s->root->error_name;
    }
    longjmp(s->stop, 1);
}

void fail_session(Session *s, Position at, const char *code,
                  const char *message, const char *hint)
{
    refuse(s->file, at, code, message, hint);
    failed_file(s);
}

void missing(Session *s, Position at)
{
    fail_session(s, at, "IMPORT_MISSING", "missing import or reference",
                 "check the path, module, selection or hash");
}

void ambiguous(Session *s, Position at)
{
    fail_session(s, at, "IMPORT_AMBIGUOUS", "ambiguous import",
                 "qualify the name or change the import list");
}

void cycle(Session *s, Position at)
{
    fail_session(s, at, "IMPORT_CYCLE", "cyclic dependency",
                 "remove a dependency in the cycle");
}

void limit(Session *s)
{
    fail_session(s, s->at, "IMPORT_LIMIT", "resolution limit reached",
                 "reduce the import graph or split the input");
}

void search_step(Session *s)
{
    if (++s->work > SEARCH_BOUND)
        limit(s);
}

void *reserve(Session *s, size_t bytes)
{
    Allocation *a;
    if (bytes > SESSION_BYTES || bytes + sizeof(*a) > SESSION_BYTES - s->bytes)
        limit(s);
    a = calloc(1, sizeof(*a) + bytes);
    if (!a)
        limit(s);
    s->bytes += sizeof(*a) + bytes;
    a->next = s->pool;
    s->pool = a;
    return a + 1;
}

char *save_text(Session *s, Text text)
{
    char *copy = reserve(s, text.len + 1);
    if (text.len)
        memcpy(copy, text.data, text.len);
    return copy;
}

const char *qualified(Session *s, const char *module, const char *name)
{
    size_t n = strlen(module);
    char *full = reserve(s, n + strlen(name) + 2);
    memcpy(full, module, n);
    full[n] = '.';
    strcpy(full + n + 1, name);
    return full;
}

int hash_text(Text text, char out[HASH_LEN + 1])
{
    unsigned i;
    if (text.len == HASH_LEN + 1 && text.data[0] == '#') {
        ++text.data;
        --text.len;
    }
    if (text.len != HASH_LEN)
        return 0;
    for (i = 0; i < HASH_LEN; ++i) {
        char c = text.data[i];
        if (c >= 'A' && c <= 'F')
            c += 'a' - 'A';
        if ((c < '0' || c > '9') && (c < 'a' || c > 'f'))
            return 0;
        out[i] = c;
    }
    out[i] = 0;
    return 1;
}

Version *known_version(Session *s, const char *hash)
{
    Version *v;
    for (v = s->versions; v; v = v->next) {
        search_step(s);
        if (!strcmp(hash, v->hash))
            return v;
    }
    return NULL;
}

void begin_session(Session *s)
{
    s->at = (Position){1, 1};
    s->file = s->root;
    s->kernel = kernel_new(s->file);
    if (!s->kernel)
        failed_file(s);
    s->uses = reserve(s, EDGE_BOUND * sizeof(Use));
    s->scratch = reserve(s, MAX_BYTES + 32);
}

void release_session(Session *s)
{
    Allocation *a = s->pool;
    if (s->root)
        keep_diagnostic(s->root);
    while (a) {
        Allocation *next = a->next;
        free(a);
        a = next;
    }
    kernel_free(s->kernel);
    free(s);
}

void check_project(File *root, const char *path, const char *db)
{
    Session *s = calloc(1, sizeof(*s));
    if (!s) {
        refuse(root, (Position){1, 1}, "IMPORT_LIMIT", "resolution limit reached",
               "reduce the import graph or split the input");
        return;
    }
    s->root = root;
    if (!setjmp(s->stop)) {
        begin_session(s);
        open_database(s, db, INSPECT);
        resolve_file(s, path);
    }
    close_database(s);
    release_session(s);
}
