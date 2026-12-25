/* Inventories for the build cases and their fixture checks. */
#ifndef KILN_S12_ENTRIES_H
#define KILN_S12_ENTRIES_H

#include "harness.h"

enum { ENTRY_MAX = 16 };

typedef struct {
    unsigned count;
    char name[ENTRY_MAX][128];
    Blob bytes[ENTRY_MAX];
    unsigned mode[ENTRY_MAX];
} Entries;

/* The number of entries, 0 for an absent directory, or -1. */
static int folder_count(const char *path)
{
    DIR *d = opendir(path);
    if (!d)
        return errno == ENOENT ? 0 : -1;
    return count_names(d);
}

static int folder_empty(const char *path)
{
    return !folder_count(path);
}

static void entries_free(Entries *e)
{
    unsigned i;
    for (i = 0; i < e->count; ++i)
        blob_free(&e->bytes[i]);
    e->count = 0;
}

static int entry_add(Entries *e, DIR *d, const char *name)
{
    struct stat st;
    if (e->count == ENTRY_MAX || strlen(name) >= sizeof(e->name[0]))
        return setup_fault("too many entries or a long name", name);
    if (fstatat(dirfd(d), name, &st, AT_SYMLINK_NOFOLLOW))
        return setup_fault("cannot get the mode", name);
    strcpy(e->name[e->count], name);
    e->mode[e->count] = (unsigned)(st.st_mode & 07777);
    e->bytes[e->count].p = NULL;
    e->bytes[e->count].n = 0;
    e->count++;
    return file_read(dirfd(d), name, &e->bytes[e->count - 1]);
}

/* An absent directory has no entries. */
static int entries_read(const char *work, const char *dir, Entries *e)
{
    char path[S12_PATH];
    const char *name;
    DIR *d;
    int ok = 1;
    e->count = 0;
    if (!path_join(path, sizeof(path), work, dir))
        return 0;
    d = opendir(path);
    if (!d)
        return errno == ENOENT ? 1 : setup_fault("cannot open", path);
    while (ok && (name = next_name(d, &ok)))
        ok = entry_add(e, d, name);
    if (!ok)
        setup_fault("cannot read the directory", path);
    if (closedir(d))
        return setup_fault("cannot close the directory", path);
    return ok;
}

#endif
