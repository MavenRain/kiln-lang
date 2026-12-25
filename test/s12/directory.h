#ifndef KILN_S12_DIRECTORY_H
#define KILN_S12_DIRECTORY_H

#include <dirent.h>
#include <errno.h>
#include <string.h>

/* Skip dot entries. A failed read ends the loop and clears the success flag.
   Work between reads can change errno, so reset it before each call. */
static const char *next_name(DIR *dir, int *ok)
{
    struct dirent *e;
    do {
        errno = 0;
        e = readdir(dir);
    } while (e && (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")));
    if (!e && errno)
        *ok = 0;
    return e ? e->d_name : NULL;
}

/* Take ownership of an open directory. A partial count is never a result. */
static int count_names(DIR *dir)
{
    int n = 0, ok = 1;
    while (next_name(dir, &ok))
        ++n;
    return closedir(dir) || !ok ? -1 : n;
}

#endif
