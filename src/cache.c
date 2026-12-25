/* One writer, one in-flight publication. A committed record is already
   visible to read-only callers, even before it enters the indexes. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include "runtime.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define BIT(i) (1u << (i))

typedef struct {
    ActionRecord row;
    unsigned reuse, change, existed, mode[BUILD_OUTPUTS];
    Digest backup[BUILD_OUTPUTS];
} Journal;

enum { RECORD_CAP = 8192 };

typedef struct {
    unsigned char data[RECORD_CAP];
    unsigned pos, limit;
    int load, bad;
} RecordIO;

/* Use one bounded field order for reading and writing. */
static void bytes(RecordIO *c, void *p, unsigned n)
{
    if (c->bad || n > c->limit - c->pos) {
        c->bad = 1;
        return;
    }
    if (c->load)
        memcpy(p, c->data + c->pos, n);
    else
        memcpy(c->data + c->pos, p, n);
    c->pos += n;
}

static void number(RecordIO *c, unsigned *n)
{
    unsigned char buf[4] = {0};
    unsigned i;
    if (!c->load)
        for (i = 0; i < 4; ++i)
            buf[i] = (unsigned char)(*n >> (8 * i));
    bytes(c, buf, 4);
    if (c->load) {
        *n = 0;
        for (i = 0; i < 4; ++i)
            *n |= (unsigned)buf[i] << (8 * i);
    }
}

static int hex(const char *s)
{
    return strspn(s, "0123456789abcdef") == 64 && !s[64];
}

static void digest(RecordIO *c, Digest *d)
{
    bytes(c, d->hex, 64);
    d->hex[64] = 0;
    if (!hex(d->hex))
        c->bad = 1;
}

static void string(RecordIO *c, char *s, unsigned max)
{
    unsigned n = c->load ? 0 : (unsigned)strlen(s);
    number(c, &n);
    if (!n || n > max) {
        c->bad = 1;
        return;
    }
    bytes(c, s, n);
    s[n] = 0;
    if (strlen(s) != n)
        c->bad = 1;
}

static void path(RecordIO *c, Location *l, int output)
{
    unsigned source = l->source;
    char buf[FS_PATH];
    number(c, &source);
    l->source = source;
    string(c, l->path, BUILD_PATH);
    if (source > 1 || (output && source) || fs_location(l, buf) != FS_OK)
        c->bad = 1;
}

static void journal_record(RecordIO *c, Journal *j)
{
    ActionRecord *r = &j->row;
    unsigned i, version = 1;
    number(c, &version);
    number(c, &j->reuse);
    number(c, &j->change);
    number(c, &j->existed);
    number(c, &r->envc);
    number(c, &r->inputs);
    number(c, &r->count);
    number(c, &r->candidates);
    number(c, &r->available);
    number(c, &r->found);
    if (version != 1 || j->reuse > 1 || r->envc > BUILD_ENV ||
        r->inputs > BUILD_ARGS || !r->count || r->count > BUILD_OUTPUTS ||
        j->change >= BIT(r->count) || (j->existed & ~j->change)) {
        c->bad = 1;
        return;
    }
    digest(c, &r->key);
    digest(c, &r->snapshot);
    digest(c, &r->command);
    digest(c, &r->pattern);
    digest(c, &r->tool);
    for (i = 0; i < r->envc; ++i) {
        string(c, r->env[i].name, BUILD_NAME);
        digest(c, &r->env[i].digest);
    }
    for (i = 0; i < r->inputs; ++i) {
        path(c, &r->reads[i].loc, 0);
        if (r->available & BIT(i))
            digest(c, &r->reads[i].digest);
    }
    for (i = 0; i < r->count; ++i) {
        path(c, &r->outputs[i].loc, 1);
        digest(c, &r->outputs[i].digest);
        if (j->existed & BIT(i)) {
            digest(c, &j->backup[i]);
            number(c, &j->mode[i]);
            if (j->mode[i] > 0777)
                c->bad = 1;
        }
    }
    if (!c->bad) {
        Digest key = r->key, snapshot = r->snapshot;
        if (!key_finish(r) || strcmp(key.hex, r->key.hex) ||
            strcmp(snapshot.hex, r->snapshot.hex))
            c->bad = 1;
    }
}

static FsCode save(int state, const char *name, Journal *j)
{
    RecordIO c = {0};
    Digest check;
    c.limit = RECORD_CAP - 64;
    journal_record(&c, j);
    if (c.bad)
        return FS_IO;
    sha3_256(check.hex, c.data, c.pos);
    memcpy(c.data + c.pos, check.hex, 64);
    return fs_store(state, name, c.data, c.pos + 64);
}

static FsCode load(int state, const char *name, Journal *j)
{
    RecordIO c = {0};
    Digest check;
    FsCode code = fs_read(state, name, c.data, RECORD_CAP, &c.limit);
    if (code != FS_OK)
        return code;
    if (c.limit < 64)
        return FS_IO;
    c.load = 1;
    c.limit -= 64;
    sha3_256(check.hex, c.data, c.limit);
    if (memcmp(check.hex, c.data + c.limit, 64))
        return FS_IO;
    memset(j, 0, sizeof(*j));
    journal_record(&c, j);
    return !c.bad && c.pos == c.limit ? FS_OK : FS_IO;
}

static int destinations(const ActionRecord *a, const ActionRecord *b)
{
    unsigned i;
    if (a->count != b->count)
        return 0;
    for (i = 0; i < a->count; ++i)
        if (!same_location(&a->outputs[i].loc, &b->outputs[i].loc))
            return 0;
    return 1;
}

static int valid_file(int fd, const char *name, const Digest *expected)
{
    Digest actual;
    return fs_digest(fd, name, &actual) == FS_OK && !strcmp(actual.hex, expected->hex);
}

static void content(char name[FS_PATH], const Digest *d)
{
    snprintf(name, FS_PATH, "content/%s", d->hex);
}

static int match(int state, const ActionRecord *probe, const ActionRecord *r)
{
    ActionRecord expected = *probe;
    unsigned i;
    expected.found = r->found;
    if (!destinations(r, probe) || !key_finish(&expected) ||
        strcmp(expected.key.hex, r->key.hex))
        return 0;
    for (i = 0; i < r->count; ++i) {
        char name[FS_PATH];
        const Digest *d = &r->outputs[i].digest;
        content(name, d);
        if (!valid_file(state, name, d))
            return 0;
    }
    return 1;
}

int cache_find(BuildTree *tree, const ActionRecord *probe, ActionRecord *hit)
{
    Journal j;
    char name[FS_PATH];
    Digest key = probe->key;
    int state = tree->state;
    if (state < 0)
        return 0;
    if (load(state, "committed", &j) == FS_OK && j.reuse &&
        !strcmp(j.row.snapshot.hex, probe->snapshot.hex)) {
        if (!match(state, probe, &j.row))
            return 0;
        *hit = j.row;
        return 1;
    }
    if (probe->candidates) {
        unsigned used;
        snprintf(name, sizeof(name), "sets/%s", probe->snapshot.hex);
        if (fs_read(state, name, key.hex, 64, &used) != FS_OK || used != 64 ||
            !hex(key.hex))
            return 0;
    }
    snprintf(name, sizeof(name), "actions/%s", key.hex);
    if (load(state, name, &j) != FS_OK || !j.reuse || strcmp(j.row.key.hex, key.hex) ||
        !match(state, probe, &j.row))
        return 0;
    *hit = j.row;
    return 1;
}

#ifndef KILN_NATIVE
/* Some volumes ignore case. There, cache_find also finds a record whose
   file name has capitals. Give the key in small letters. */
static int named_key(const char *file, Digest *key)
{
    unsigned i;
    for (i = 0; i + 1 < sizeof(key->hex) && file[i]; ++i) {
        char c = file[i];
        key->hex[i] = c >= 'A' && c <= 'F' ? (char)(c - 'A' + 'a') : c;
    }
    key->hex[i] = 0;
    return !file[i] && hex(key->hex);
}

/* Let cache_find decide, so that a run and its inventory have one rule.
   Two records can have one snapshot, and only the record that the set
   names can be found. Compare the key of the hit for this reason. */
static int eligible(BuildTree *tree, const char *file, ActionRecord *hit)
{
    Journal j;
    Digest key;
    char name[FS_PATH];
    if (!named_key(file, &key))
        return 0;
    snprintf(name, sizeof(name), "actions/%s", key.hex);
    return load(tree->state, name, &j) == FS_OK && !strcmp(j.row.key.hex, key.hex) &&
           cache_find(tree, &j.row, hit) && !strcmp(hit->key.hex, key.hex);
}

/* Where case counts, one record can have two names. Count it one time. */
static int listed(const CacheList *list, const ActionRecord *r)
{
    unsigned i;
    for (i = 0; i < list->count && i < CACHE_LIST; ++i)
        if (!strcmp(list->entry[i].key.hex, r->key.hex))
            return 1;
    return 0;
}

/* Count an entry that has no place. The caller must see that the list
   is not complete. */
static void list_entry(CacheList *list, const ActionRecord *r)
{
    if (list->count < CACHE_LIST) {
        CacheEntry *e = &list->entry[list->count];
        unsigned i;
        e->key = r->key;
        e->snapshot = r->snapshot;
        e->count = r->count;
        for (i = 0; i < r->count; ++i)
            e->output[i] = r->outputs[i].digest;
    }
    ++list->count;
}

/* A fault is not an empty inventory. The caller then starts no run.
   After a stop, the run that follows reports the interrupt. */
FsCode cache_list(BuildTree *tree, volatile sig_atomic_t *stop, CacheList *list)
{
    DIR *stream;
    FsCode code;
    int fd;
    list->count = 0;
    if (tree->state < 0)
        return FS_OK;
    code = fs_directory(tree->state, "actions", 0, &fd);
    if (code != FS_OK)
        return code == FS_NOT_FOUND ? FS_OK : code;
    stream = fdopendir(fd);
    if (!stream) {
        close(fd);
        return FS_IO;
    }
    while (list->count <= CACHE_LIST && !(stop && *stop)) {
        ActionRecord hit;
        struct dirent *p;
        errno = 0;
        p = readdir(stream);
        if (!p) {
            if (errno)
                code = fs_error(errno);
            break;
        }
        if (eligible(tree, p->d_name, &hit) && !listed(list, &hit))
            list_entry(list, &hit);
    }
    if (closedir(stream) && code == FS_OK)
        code = FS_IO;
    return code;
}
#endif

static void last_path(const ActionRecord *r, char name[FS_PATH])
{
    Digest family;
    key_family(r, &family);
    snprintf(name, FS_PATH, "last/%s", family.hex);
}

int cache_last(BuildTree *tree, const ActionRecord *probe, ActionRecord *old)
{
    Journal j;
    char name[FS_PATH];
    if (tree->state < 0)
        return 0;
    if (load(tree->state, "committed", &j) == FS_OK && destinations(probe, &j.row)) {
        *old = j.row;
        return 1;
    }
    last_path(probe, name);
    if (load(tree->state, name, &j) != FS_OK || !destinations(probe, &j.row))
        return 0;
    *old = j.row;
    return 1;
}

FsCode cache_upload(BuildTree *tree, const ActionJob *job, const ActionRecord *r)
{
    unsigned i;
    for (i = 0; i < r->count; ++i) {
        char src[FS_PATH], dst[FS_PATH], file[FS_PATH];
        const Artifact *a = &r->outputs[i];
        FsCode code = fs_location(&a->loc, file);
        if (code != FS_OK)
            return code;
        content(dst, &a->digest);
        snprintf(src, sizeof(src), "out/%s", file);
        if (!valid_file(tree->state, dst, &a->digest)) {
            code = fs_copy(job->fd, src, tree->state, dst, 0600, &a->digest);
            if (code != FS_OK)
                return code;
        }
    }
    return FS_OK;
}

/* Store the previous projection before writing the intent. It need
   not belong to any previous result. Never index a backup as a hit. */
static FsCode prepare(BuildTree *tree, Journal *j)
{
    unsigned i;
    for (i = 0; i < j->row.count; ++i) {
        char file[FS_PATH], name[FS_PATH];
        const Artifact *a = &j->row.outputs[i];
        Digest *d = &j->backup[i];
        FsCode code = fs_location(&a->loc, file);
        int fd;
        struct stat st;
        if (code != FS_OK || a->loc.source)
            return FS_OUTSIDE;
        content(name, &a->digest);
        if (!valid_file(tree->state, name, &a->digest))
            return FS_IO;
        code = fs_digest(tree->root, file, d);
        if (code == FS_NOT_FOUND) {
            j->change |= BIT(i);
            continue;
        }
        if (code != FS_OK)
            return code;
        if (!strcmp(d->hex, a->digest.hex))
            continue;
        j->change |= BIT(i);
        j->existed |= BIT(i);
        code = fs_file(tree->root, file, &fd);
        if (code != FS_OK)
            return code;
        if (fstat(fd, &st))
            code = fs_error(errno);
        close(fd);
        if (code != FS_OK)
            return code;
        j->mode[i] = st.st_mode & 0777;
        snprintf(name, sizeof(name), "backup.%u", i);
        code = fs_copy(tree->root, file, tree->state, name, 0600, d);
        if (code != FS_OK)
            return code;
    }
    return FS_OK;
}

static FsCode discard_backups(int state, unsigned mask)
{
    unsigned i;
    for (i = 0; i < BUILD_OUTPUTS; ++i) {
        char name[FS_PATH];
        FsCode code;
        if (!(mask & BIT(i)))
            continue;
        snprintf(name, sizeof(name), "backup.%u", i);
        code = fs_remove(state, name);
        if (code != FS_OK && code != FS_NOT_FOUND)
            return code;
    }
    return FS_OK;
}

static FsCode restore(BuildTree *tree, const Journal *j)
{
    unsigned i;
    for (i = 0; i < j->row.count; ++i) {
        char file[FS_PATH], name[FS_PATH];
        FsCode code;
        if (!(j->change & BIT(i)))
            continue;
        code = fs_location(&j->row.outputs[i].loc, file);
        if (code != FS_OK)
            return code;
        if (j->existed & BIT(i)) {
            const Digest *d = &j->backup[i];
            snprintf(name, sizeof(name), "backup.%u", i);
            code = fs_copy(tree->state, name, tree->root, file, j->mode[i], d);
            if (code == FS_OK && !valid_file(tree->root, file, d))
                code = FS_IO;
        } else {
            code = fs_remove(tree->root, file);
            if (code == FS_NOT_FOUND)
                code = FS_OK;
        }
        if (code != FS_OK)
            return code;
    }
    {
        FsCode code = fs_remove(tree->state, "pending");
        return code == FS_OK ? discard_backups(tree->state, j->existed) : code;
    }
}

static FsCode finish(int state, Journal *j)
{
    char name[FS_PATH];
    FsCode code = discard_backups(state, j->existed);
    if (code != FS_OK)
        return code;
    j->change = j->existed = 0;
    if (j->reuse) {
        snprintf(name, sizeof(name), "actions/%s", j->row.key.hex);
        code = save(state, name, j);
        if (code != FS_OK)
            return code;
        if (j->row.candidates) {
            snprintf(name, sizeof(name), "sets/%s", j->row.snapshot.hex);
            code = fs_store(state, name, j->row.key.hex, 64);
            if (code != FS_OK)
                return code;
        }
    }
    last_path(&j->row, name);
    code = save(state, name, j);
    return code != FS_OK ? code : fs_remove(state, "committed");
}

/* Dry queries may see one valid journal. Do not promise a hit when
   replay cannot establish which action completed. */
FsCode cache_inspect(BuildTree *tree)
{
    Journal j;
    unsigned i;
    FsCode pending, committed;
    if (tree->state < 0)
        return FS_OK;
    pending = load(tree->state, "pending", &j);
    if (pending == FS_OK) {
        for (i = 0; i < j.row.count; ++i) {
            char name[FS_PATH];
            if (!(j.existed & BIT(i)))
                continue;
            snprintf(name, sizeof(name), "backup.%u", i);
            if (!valid_file(tree->state, name, &j.backup[i]))
                return FS_IO;
        }
    } else if (pending != FS_NOT_FOUND) {
        return pending;
    }
    committed = load(tree->state, "committed", &j);
    if (committed == FS_NOT_FOUND)
        return FS_OK;
    if (pending == FS_OK)
        return FS_IO;
    return committed;
}

static FsCode replay(BuildTree *tree)
{
    Journal j;
    FsCode code = load(tree->state, "pending", &j);
    if (code == FS_OK) {
        code = restore(tree, &j);
        if (code != FS_OK)
            return code;
    } else if (code != FS_NOT_FOUND) {
        return code;
    }
    code = load(tree->state, "committed", &j);
    if (code == FS_NOT_FOUND)
        return FS_OK;
    return code == FS_OK ? finish(tree->state, &j) : code;
}

FsCode cache_recover(BuildTree *tree)
{
    FsCode code = cache_inspect(tree);
    unsigned i;
    if (code == FS_OK)
        code = replay(tree);
    if (code == FS_OK)
        code = discard_backups(tree->state, BIT(BUILD_OUTPUTS) - 1);
    for (i = 0; i < 2 * BUILD_SLOTS && code == FS_OK; ++i) {
        ActionJob job;
        job.fd = -1;
        snprintf(job.stage, sizeof(job.stage), "work.%u", i);
        code = stage_close(tree, &job);
    }
    return code;
}

FsCode cache_install(BuildTree *tree, const ActionRecord *row, int reusable,
                     volatile sig_atomic_t *stop, void (*observe)(unsigned))
{
    Journal j = {0};
    FsCode code = replay(tree);
    unsigned i;
    if (code != FS_OK)
        return code;
    j.row = *row;
    j.reuse = reusable;
    if (stop && *stop)
        return FS_IO;
    code = prepare(tree, &j);
    if (code != FS_OK) {
        discard_backups(tree->state, j.existed);
        return code;
    }
    if (!j.change && reusable) {
        ActionRecord last, hit;
        if (cache_last(tree, row, &last) && !strcmp(last.key.hex, row->key.hex) &&
            cache_find(tree, row, &hit)) {
            for (i = 0; i < row->count; ++i)
                if (strcmp(hit.outputs[i].digest.hex, row->outputs[i].digest.hex))
                    break;
            if (i == row->count)
                return FS_OK;
        }
    }
    code = save(tree->state, "pending", &j);
    if (code != FS_OK) {
        discard_backups(tree->state, j.existed);
        return code;
    }
    for (i = 0; i < row->count && code == FS_OK; ++i) {
        char file[FS_PATH], name[FS_PATH];
        const Artifact *a = &row->outputs[i];
        if (stop && *stop)
            break;
        if (j.change & BIT(i)) {
            code = fs_location(&a->loc, file);
            content(name, &a->digest);
            if (code == FS_OK)
                code = fs_copy(tree->state, name, tree->root, file, 0600, &a->digest);
            if (code == FS_OK && !valid_file(tree->root, file, &a->digest))
                code = FS_IO;
        }
        if (observe && code == FS_OK)
            observe(i + 1);
    }
    if (stop && *stop)
        code = FS_IO;
    if (code == FS_OK && renameat(tree->state, "pending", tree->state, "committed"))
        code = fs_error(errno);
    if (code != FS_OK) {
        FsCode rollback = restore(tree, &j);
        return rollback == FS_OK ? code : rollback;
    }
    if (observe)
        observe(row->count + 1);
    /* The rename is the commit point. If an index write fails, keep
       committed for a reader and require replay before the next write. */
    finish(tree->state, &j);
    return FS_OK;
}
