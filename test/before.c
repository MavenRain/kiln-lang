/* Inject a real SIGINT on entry to the file read, before the target
   is known. The normal reader and checker still process the file. */
#include "../src/database.h"
#include "../src/runtime.h"

static int signalled_read(const char *name, char *data, size_t *n)
{
    if (raise(SIGINT))
        return 0;
    return read_regular(name, data, n);
}

#define read_regular signalled_read
#include "../src/main.c"
