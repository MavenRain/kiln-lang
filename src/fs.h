#ifndef KILN_FS_H
#define KILN_FS_H

#include "build.h"
#include "sha3.h"

typedef enum {
    FS_OK, FS_NOT_FOUND, FS_PERMISSION, FS_NOT_DIR, FS_SPACE,
    FS_IO, FS_OUTSIDE, FS_OVER
} FsCode;

typedef struct {
    FsCode code;
    unsigned count;
    union {
        unsigned char bytes[ACT_BYTES];
        char names[ACT_NAMES][256];
        Digest digest;
    } data;
} FsReply;

typedef FsCode (*FileWriter)(int fd, void *source);
enum { FS_PATH = 512, FS_DEPTH = 32 };

void fs_watch(void (*service)(void *), void *context);
void fs_progress(void);
const char *fs_case(FsCode code);
FsCode fs_error(int error);
FsCode fs_directory(int root, const char *path, int create, int *dir);
FsCode fs_file(int root, const char *path, int *fd);
FsCode fs_atomic(int root, const char *path, unsigned mode, FileWriter write_file, void *arg);
FsCode fs_bytes(int fd, const void *bytes, size_t length);
FsCode fs_store(int root, const char *path, const void *bytes, size_t length);
FsCode fs_read(int root, const char *path, void *bytes, unsigned cap, unsigned *used);
FsCode fs_digest(int root, const char *path, Digest *digest);
FsCode fs_copy(int from, const char *src, int to, const char *dst, unsigned mode,
               const Digest *expected);
FsCode fs_remove(int root, const char *path);
FsCode fs_location(const Location *loc, char path[FS_PATH]);
void file_effect(int root, const BuildAct *act, FsReply *reply);

#endif
