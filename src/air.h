#ifndef KILN_AIR_H
#define KILN_AIR_H

#include "build.h"
#include "proof_internal.h"

/* See docs/AIR.md. The first commitment is a separate public input.
   No C object layout is a wire format. The only owned output is
   AirProof.data. Free it after use. */
enum {
    AIR_SOURCES_MAX = 8, AIR_CACHE_SLOTS = 8, AIR_FILE_MAX = 135,
    AIR_FILES = AIR_SOURCES_MAX + BUILD_SLOTS * BUILD_OUTPUTS,
    AIR_ROWS_MIN = 256, AIR_ROWS_MAX = 2048,
    AIR_PUBLIC_CAP = 32768, AIR_PROOF_CAP = 7227856
};

typedef enum {
    AIR_OK, AIR_ARGUMENT, AIR_LENGTH, AIR_FORMAT, AIR_PLAN, AIR_SOURCES,
    AIR_LIMIT, AIR_OUTCOME, AIR_FILE, AIR_WITNESS, AIR_DENOMINATOR,
    AIR_BALANCE, AIR_CONSTRAINT, AIR_MEMORY, AIR_ENTROPY, AIR_HEADER,
    AIR_COIN, AIR_RESIDUE, AIR_PATH, AIR_QUOTIENT, AIR_FOLD, AIR_FINAL
} AirError;
typedef enum { AIR_DIGEST, AIR_BYTES } AirMode;
typedef enum { AIR_SKIP, AIR_HIT, AIR_RUN, AIR_REPEAT } AirDecision;
typedef struct { AirDecision decision; unsigned found; } AirOutcome;
typedef struct {
    AirMode mode;
    unsigned force, repeat;
    AirOutcome step[BUILD_SLOTS];
} AirOptions;

typedef struct {
    BuildGraph graph;
    AirOptions options;
    ZkDigest plan, source, cache, output;
} AirStatement;
typedef struct {
    unsigned valid;
    ZkDigest snapshot, binding;
} AirEntry;
typedef struct { unsigned n; unsigned char bytes[AIR_FILE_MAX]; } AirFile;
typedef struct {
    BuildGraph graph;
    ZkDigest blind[4];
    AirEntry cache[AIR_CACHE_SLOTS];
    AirFile file[AIR_FILES];
    char visits[4 * BUILD_SLOTS + 1];
} AirWitness;
typedef struct {
    ZkDigest command[BUILD_SLOTS], snapshot[BUILD_SLOTS];
    ZkDigest key[BUILD_SLOTS], binding[BUILD_SLOTS];
} AirReceipt;
typedef struct { ZkDigest digest; } AirInitial;
typedef struct { unsigned char *data; size_t n; } AirProof;
typedef struct {
    unsigned used, m, n, h, rounds;
    size_t bytes;
} AirShape;
typedef struct {
    uint64_t inversions, file_cells, rounds;
} AirTraceWork;
typedef struct {
    uint64_t transforms, checks, identities, leaves, folds, openings;
    size_t entropy;
    AirTraceWork trace;
} AirWork;

const char *air_error(AirError error);
AirError air_count(const BuildGraph *graph, AirShape *shape);
AirError air_shape(const AirStatement *s, AirShape *shape);
AirError air_encode(const AirStatement *s, unsigned char *out, size_t cap, size_t *n);
AirError air_decode(const unsigned char *data, size_t n, AirStatement *s);
AirError air_commit(const AirWitness *w, const AirOptions *options,
                    AirStatement *claim, AirReceipt *receipt);
AirError air_prove(const AirStatement *s, const AirWitness *w, AirInitial *first,
                   AirProof *proof, AirWork *work);
AirError air_verify(const AirStatement *s, const AirInitial *first,
                    const unsigned char *data, size_t n);
int air_verify_input(const char *root);
/* The session form of verify, in runproof.c. record can be NULL. */
int air_verify_files(const char *proof, const char *statement, const char *record);
/* The MCP server, in runproof.c. */
int air_verify_mcp(const char *record);
/* The HTTP server on 127.0.0.1, in runproof.c. With port 0 the system selects one. */
int air_verify_serve(const char *record, unsigned port);
int air_prove_input(const BuildGraph *graph);

#endif
