#ifndef KILN_STORE_H
#define KILN_STORE_H

#include "kernel.h"

enum {
    HASH_LEN = 64, FILE_BOUND = 32, IMPORT_BOUND = 256,
    MEMBER_BOUND = 4096, EDGE_BOUND = 65536, GRAPH_DEPTH = 128,
    SESSION_BYTES = 128 * 1024 * 1024, SEARCH_BOUND = 16777216
};

typedef struct Session Session;
typedef struct Source Source;
typedef struct Member Member;
typedef struct Binding Binding;
typedef struct Version Version;
typedef struct Allocation Allocation;
typedef struct Database Database;
typedef struct Job Job;
typedef struct PendingPin PendingPin;
typedef struct Codec Codec;

/* The hash edge identifies content. Only a live occurrence also has
   a name edge. Two equal hashes can have independent name edges. */
typedef struct {
    Member *live;
    Version *version;
    char *slot;
    PendingPin *pin;
} Use;

struct Version {
    char hash[HASH_LEN + 1], type_hash[HASH_LEN + 1];
    const char *text, *type;
    Global *checked;
    Kind kind;
    unsigned char *program;
    unsigned length, height;
    int independent, loading;
    Version *next;
};

struct Member {
    const char *module, *name, *full;
    Version *version;
    Use *uses;
    unsigned count;
    int id, revisiting, failed;
    Job *pending;
    Member *next;
};

struct Source {
    const char *path, *module;
    File *file;
    unsigned long long device, inode;
    int visiting;
    Member *members;
    Binding *scope;
    Source *next;
};

struct Session {
    File *root, *file;
    Kernel *kernel;
    Database *db;
    Codec *codec;
    Allocation *pool;
    size_t bytes;
    unsigned files, imports, members, edges, work;
    Source *sources;
    Version *versions;
    Use *uses;
    char *scratch;
    Position at;
    jmp_buf stop;
};

void sha3_256(char out[65], const void *input, size_t length);
void *reserve(Session *s, size_t bytes);
char *save_text(Session *s, Text text);
const char *qualified(Session *s, const char *module, const char *name);
void fail_session(Session *s, Position at, const char *code,
                  const char *message, const char *hint);
void failed_file(Session *s);
void missing(Session *s, Position at);
void ambiguous(Session *s, Position at);
void cycle(Session *s, Position at);
void limit(Session *s);
void search_step(Session *s);
void release_session(Session *s);
void begin_session(Session *s);
int hash_text(Text text, char out[HASH_LEN + 1]);
const char *next_reference(const char *text);
unsigned reference_count(const char *text);
Version *known_version(Session *s, const char *hash);
void invalid_store(Session *s);
void encode_program(Session *s, Version *v, unsigned base, Global **links, unsigned count);
void restore_program(Session *s, Version *v, Global **links, unsigned count);
int read_regular(const char *path, char *data, size_t *length);
void resolve_file(Session *s, const char *path);
void check_project(File *root, const char *path, const char *db);

#endif
