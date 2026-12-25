#ifndef KILN_AIR_INTERNAL_H
#define KILN_AIR_INTERNAL_H

#include "air.h"

enum {
    AIR_A = 0, AIR_V = 1600, AIR_J = AIR_V + 1088, AIR_COUNT = AIR_J + 136,
    AIR_MAIN = AIR_COUNT + 1, AIR_PORTS = 136, AIR_LOOKUP = AIR_PORTS + 1,
    AIR_PARTS = 6, AIR_MASKED = AIR_PARTS + 1,
    AIR_POINTS = 16 * AIR_ROWS_MAX, AIR_QUERIES = 64, AIR_ROUNDS = 12,
    AIR_BODY = 4096, AIR_BLINDS = 0, AIR_RECORD = 1
};
typedef enum {
    AIR_PAD, AIR_RANDOM, AIR_ENTRY, AIR_INPUT, AIR_ABSORB, AIR_FILE_BLOCK,
    AIR_ROUND, AIR_RESULT, AIR_DISTINCT, AIR_COMPARE, AIR_EVENT
} AirOp;
typedef struct {
    unsigned id;
    int weight;
    unsigned char fixed, value, secret;
} AirPort;
typedef struct {
    AirOp op;
    unsigned arg, offset, first, last, eligible, hit;
    AirPort port[AIR_PORTS];
} AirRow;
typedef struct {
    unsigned sources, files, jobs;
    Location source[AIR_SOURCES_MAX];
    unsigned output[BUILD_SLOTS];
} AirFiles;
typedef struct {
    AirStatement public;
    AirFiles index;
    AirShape shape;
    unsigned command[BUILD_SLOTS], key[BUILD_SLOTS], binding[BUILD_SLOTS];
    unsigned plan, source, cache, output;
    unsigned tags; /* 0 for S9 */
    AirRow row[AIR_ROWS_MAX];
} AirCircuit;
typedef struct {
    unsigned char bytes[AIR_BODY], hole[AIR_BODY];
    unsigned n;
} AirCommand;

int air_from_hex(const Digest *d, ZkDigest *out);
void air_hex(ZkDigest d, Digest *out);
int air_command(const BuildRule *rule, AirCommand *out);
AirError air_plan_hash(const BuildGraph *graph, ZkDigest *out);
AirError air_index(BuildGraph *graph, AirFiles *index);
AirError air_match_plan(const AirStatement *s, BuildGraph *graph, AirFiles *index);
AirError air_options(const BuildGraph *graph, const AirOptions *o);
int air_locate(const BuildGraph *g, const AirFiles *f, const Location *loc);
AirError air_compile(const AirStatement *s, AirCircuit *c);
AirError air_size(unsigned used, AirShape *shape);

/* One fixed selector for each AirOp, then boundary selectors and
   public coefficients for the byte ports. */
enum {
    AF_FIRST_BLOCK = AIR_EVENT+1, AF_TO_ROUND, AF_FIRST_LOOK, AF_MORE_LOOK,
    AF_ELIGIBLE, AF_LAST_ELIGIBLE, AF_EXPECT_HIT,
    AF_FIRST_EVENT, AF_LAST_EVENT, AF_ZERO, AF_RC,
    AF_ID = AF_RC+64, AF_WEIGHT = AF_ID+AIR_PORTS,
    AF_FIXED = AF_WEIGHT+AIR_PORTS, AF_VALUE = AF_FIXED+AIR_PORTS,
    AF_SECRET = AF_VALUE+AIR_PORTS, AIR_FIXED = AF_SECRET+AIR_PORTS,
    AIR_IDENTITIES = 12288
};
enum { AE_START = 0, AE_FINISH = 8, AE_ACTIVE = 16, AE_DONE = 24, AE_BUSY = 32 };
typedef struct { ZkFp x[AIR_MAIN]; } AirMain;
typedef struct { ZkE y[AIR_LOOKUP]; } AirLookup;
typedef struct { ZkFp v[AIR_FIXED]; } AirFixed;
typedef struct { ZkE q[AIR_MASKED]; } AirParts;
typedef struct { unsigned row, identity; } AirFault;
typedef struct { unsigned count, failed; ZkE value; } AirEval;

extern const uint64_t air_iota[24];
extern const unsigned air_rho[25];
AirError air_trace(const AirCircuit *c, const AirWitness *w, AirMain *rows);
AirError air_trace_work(const AirCircuit *c, const AirWitness *w, AirMain *rows,
                        AirTraceWork *work);
void air_fixed(const AirCircuit *c, unsigned i, AirFixed *fixed);
void air_ports(const AirFixed *fixed, const AirMain *row, ZkFp *port);
AirError air_lookup(const AirCircuit *c, const AirMain *rows, ZkE z,
                    AirLookup *lookup, AirFault *where);
AirEval air_eval(const AirCircuit *c, const AirFixed *fixed,
                 const AirMain *row, const AirMain *next, const AirLookup *lookup,
                 const AirLookup *following, ZkE z, const ZkE *powers);
AirError air_audit(const AirCircuit *c, const AirMain *row, const AirLookup *lookup,
                   ZkE z, AirFault *where);

enum {
    AIR_HEADER_BYTES = 32, AIR_TREE_MAX = AIR_ROUNDS+2,
    AIR_ROW_BYTES = AIR_MAIN*8,
    AIR_BATCH = AIR_MAIN+AIR_LOOKUP+AIR_PARTS
};
typedef enum { AIR_POLE = 1, AIR_ALPHA, AIR_LAMBDA, AIR_ROUND_COIN } AirCoin;
typedef struct { unsigned n; ZkDigest state; } AirTranscript;
typedef struct {
    ZkE pole, alpha, lambda, fold[AIR_ROUNDS], constant;
    ZkDigest root[AIR_TREE_MAX], seal;
} AirChallenges;
void air_header(unsigned char out[32], const AirShape *s);
ZkDigest air_leaf(unsigned n, unsigned tree, unsigned i, const ZkSalt *salt,
                  const unsigned char *row, unsigned width);
ZkDigest air_parent(unsigned n, unsigned tree, unsigned i, unsigned height,
                    ZkDigest left, ZkDigest right);
AirTranscript air_begin(const AirShape *s, const unsigned char header[32],
                        ZkDigest claim, ZkDigest first);
void air_bind(AirTranscript *t, unsigned tree, ZkDigest root);
int air_coin(AirTranscript *t, AirCoin kind, unsigned round, ZkE *coin);
ZkDigest air_seal(const AirTranscript *t, ZkE value);
unsigned air_query(unsigned n, ZkDigest seal, unsigned query);
ZkFp air_point(unsigned n, unsigned round, unsigned i);
void air_powers(ZkE *out, ZkE alpha, unsigned count);
ZkE air_batch(const AirMain *row, const AirLookup *lookup,
              const AirParts *parts, const ZkE *powers);
unsigned air_width(unsigned tree);
void air_serialize(unsigned tree, const void *values, unsigned char *bytes);
AirError air_read_public(AirStatement *s);
int air_refuse(AirError e);

/* The session relation. Entry i of the tags and of the blinders is
   representative i in slot order. It is not slot i. */
enum { AIR_LINK_BLINDS = 4, AIR_LINK_BYTES = 68, AIR_LINK_ROWS = 26 };
typedef struct { unsigned count; ZkDigest tag[BUILD_SLOTS]; } AirTags;
typedef struct { unsigned count; ZkDigest blind[BUILD_SLOTS]; } AirBlinders;
typedef struct { ZkDigest digest; } AirSessionDigest;

/* The output binding B of S9, from the key and the digests of the outputs. */
void air_binding(const ZkDigest *key, const ZkDigest *files, unsigned count, ZkDigest *out);
void air_link_tag(const ZkDigest *blinder, const ZkDigest *binding, ZkDigest *tag);
AirError air_compile_session(const AirStatement *s, const AirTags *tags, AirCircuit *c);
AirError air_trace_session(const AirCircuit *c, const AirWitness *w,
                           const AirBlinders *links, AirMain *rows, AirTraceWork *work);
void air_session_header(unsigned char out[32], const AirShape *s);
void air_session_begin(const AirShape *s, const unsigned char header[32],
                       const AirSessionDigest *session, const ZkDigest *first,
                       AirTranscript *out);

/* The session digest covers the main root. So the prover commits the main
   rows, gives the root to this function one time and gets the digest. An
   error from the function ends the proof and comes back unchanged. */
typedef AirError (*AirDigestOf)(void *context, const AirInitial *first,
                                AirSessionDigest *session);
AirError air_prove_session(const AirStatement *s, const AirWitness *w,
                           const AirTags *tags, const AirBlinders *links,
                           AirDigestOf digest, void *context,
                           AirInitial *first, AirProof *out, AirWork *work);
/* The caller must know that the digest covers the statement, the tags and
   the main root. This function does not calculate the digest. */
AirError air_verify_session(const AirStatement *s, const AirTags *tags,
                            const AirSessionDigest *session, const AirInitial *first,
                            const unsigned char *data, size_t n);

#endif
