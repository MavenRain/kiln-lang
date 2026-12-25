/* Private coset extension, commitments and proof generation. */
#include "air_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    FILE *file;
#ifdef KILN_AIR_TEST
    int (*test_read)(void *, unsigned char *, size_t);
    void *context;
#endif
} AirSource;

/* The private and public inputs that S9 does not have. */
typedef struct {
    const AirTags *tags;
    const AirBlinders *links;
    AirDigestOf digest;
    void *context;
} AirSession;

typedef struct {
    unsigned count;
    const unsigned char *rows;
    size_t stride;
    ZkSalt *salts;
    ZkDigest *nodes;
} Tree;

typedef struct {
    AirCircuit c;
    AirSource *source;
    const AirSession *session; /* NULL for an S9 proof */
    AirWork work;
    AirMain *trace, *main;
    AirLookup *lookup, *aux;
    AirFixed *fixed;
    AirParts *parts;
    ZkFp *basis, *shift, *unshift, *a;
    ZkE *division, *layers[AIR_ROUNDS+1];
    ZkE powers[AIR_IDENTITIES];
    Tree tree[AIR_TREE_MAX];
    AirTranscript transcript;
    ZkE pole;
    ZkDigest seal;
    unsigned char *data;
    size_t used, allocated;
} Prover;

typedef char AirBounds[(AIR_FIXED <= 768 && AIR_BATCH+1 <= AIR_IDENTITIES &&
                        sizeof(AirMain) == AIR_ROW_BYTES &&
                        sizeof(AirParts) == AIR_MASKED*sizeof(ZkE) &&
                        sizeof(AirLookup) == AIR_LOOKUP*sizeof(ZkE)) ? 1 : -1];

static int entropy(Prover *p, unsigned char *bytes, size_t n)
{
    AirSource *source = p->source;
#ifdef KILN_AIR_TEST
    if (source->test_read) {
        if (!source->test_read(source->context, bytes, n))
            return 0;
    } else
#endif
    if (!source->file || fread(bytes, 1, n, source->file) != n || ferror(source->file))
        return 0;
    p->work.entropy += n;
    return 1;
}

static int sample(Prover *p, ZkFp *f)
{
    unsigned char b[8];
    unsigned i;
    for (i = 0; i < 16; ++i) {
        if (!entropy(p, b, sizeof(b)))
            return 0;
        if (zk_decode_f(b, f))
            return 1;
    }
    return 0;
}

static void *space(Prover *p, size_t n, size_t width)
{
    ZkLength size;
    if (!zk_size(p->allocated, n, width, 1280u*1024*1024, &size))
        return NULL;
    p->allocated = size.n;
    return calloc(n, width);
}

static void release_prover(Prover *p)
{
    unsigned j;
    for (j = 0; j < AIR_TREE_MAX; ++j) {
        free(p->tree[j].nodes);
        free(p->tree[j].salts);
    }
    for (j = 0; j <= AIR_ROUNDS; ++j)
        free(p->layers[j]);
    free(p->trace);
    free(p->main);
    free(p->lookup);
    free(p->aux);
    free(p->fixed);
    free(p->parts);
    free(p->basis);
    free(p->shift);
    free(p->unshift);
    free(p->a);
    free(p->division);
    free(p->data);
    free(p);
}

/* The private arrays have only checked, power-of-two lengths.
   Use the same table of roots for every divisor of the full size. */
static void transform(ZkFp *a, unsigned n, const ZkFp *roots, unsigned size, int inverse)
{
    unsigned i, j, span;
    for (i = 1, j = 0; i < n; ++i) {
        unsigned bit = n >> 1;
        while (j & bit) {
            j ^= bit;
            bit >>= 1;
        }
        j ^= bit;
        if (j > i) {
            ZkFp tmp = a[i];
            a[i] = a[j];
            a[j] = tmp;
        }
    }
    for (span = 2; span <= n; span *= 2) {
        unsigned half = span/2, step = size/span;
        if (inverse)
            step = size-step;
        for (i = 0; i < n; i += span) {
            unsigned index = 0;
            for (j = i; j < i+half; ++j) {
                ZkFp b = a[j], c = zk_fmul(a[j+half], roots[index]);
                a[j] = zk_fadd(b,c);
                a[j+half] = zk_fsub(b,c);
                index = (index+step) & (size-1);
            }
        }
    }
    if (inverse) {
        ZkFp f = zk_pow((ZkFp){n}, ZK_PRIME-2);
        for (i = 0; i < n; ++i)
            a[i] = zk_fmul(a[i], f);
    }
}

static int setup(Prover *p)
{
    unsigned m = p->c.shape.m, n = p->c.shape.n, i;
    ZkFp g = zk_pow((ZkFp){7}, (ZK_PRIME-1)/n);
    ZkFp inv = zk_pow((ZkFp){7}, ZK_PRIME-2);
    p->allocated = sizeof(*p);
    p->trace = space(p, m, sizeof(AirMain));
    p->lookup = space(p, m, sizeof(AirLookup));
    p->a = space(p, n, sizeof(ZkFp));
    p->basis = space(p, n, sizeof(ZkFp));
    p->shift = space(p, n, sizeof(ZkFp));
    p->unshift = space(p, n, sizeof(ZkFp));
    p->data = space(p, p->c.shape.bytes, 1);
    if (!p->trace || !p->lookup || !p->a || !p->basis || !p->shift ||
        !p->unshift || !p->data)
        return 0;
    p->basis[0].v = p->shift[0].v = p->unshift[0].v = 1;
    for (i = 1; i < n; ++i) {
        p->basis[i] = zk_fmul(p->basis[i-1], g);
        p->shift[i] = zk_fmul(p->shift[i-1], (ZkFp){7});
        p->unshift[i] = zk_fmul(p->unshift[i-1], inv);
    }
    return 1;
}

static void coefficients(Prover *p, unsigned length)
{
    transform(p->a, length, p->basis, p->c.shape.n, 1);
    ++p->work.transforms;
}

static void evaluate(Prover *p, unsigned count, unsigned length)
{
    unsigned i;
    for (i = 0; i < count; ++i)
        p->a[i] = zk_fmul(p->a[i], p->shift[i]);
    memset(p->a+count, 0, (length-count)*sizeof(ZkFp));
    transform(p->a, length, p->basis, p->c.shape.n, 0);
    ++p->work.transforms;
}

static int blind(Prover *p)
{
    unsigned i, m = p->c.shape.m;
    coefficients(p, m);
    for (i = 0; i < m; ++i) {
        ZkFp b;
        if (!sample(p, &b))
            return 0;
        p->a[i] = zk_fsub(p->a[i], b);
        p->a[m+i] = b;
    }
    evaluate(p, 2*m, p->c.shape.n);
    return 1;
}

static AirError extend_main(Prover *p)
{
    unsigned i, j, n = p->c.shape.n;
    p->main = space(p, n, sizeof(AirMain));
    if (!p->main)
        return AIR_MEMORY;
    for (j = 0; j < AIR_MAIN; ++j) {
        for (i = 0; i < p->c.shape.m; ++i)
            p->a[i] = p->trace[i].x[j];
        if (!blind(p))
            return AIR_ENTROPY;
        for (i = 0; i < n; ++i)
            p->main[i].x[j] = p->a[i];
    }
    return AIR_OK;
}

static ZkFp *coord(ZkE *e, unsigned second)
{
    return second ? &e->b : &e->a;
}

static AirError extend_lookup(Prover *p)
{
    unsigned i, j, k, n = p->c.shape.n;
    p->aux = space(p, n, sizeof(AirLookup));
    if (!p->aux)
        return AIR_MEMORY;
    for (j = 0; j < AIR_LOOKUP; ++j) {
        for (k = 0; k < 2; ++k) {
            for (i = 0; i < p->c.shape.m; ++i)
                p->a[i] = *coord(&p->lookup[i].y[j], k);
            if (!blind(p))
                return AIR_ENTROPY;
            for (i = 0; i < n; ++i)
                *coord(&p->aux[i].y[j], k) = p->a[i];
        }
    }
    return AIR_OK;
}

static int extend_fixed(Prover *p)
{
    unsigned i, j, m = p->c.shape.m;
    p->fixed = space(p, 8*m, sizeof(AirFixed));
    if (!p->fixed)
        return 0;
    for (i = 0; i < m; ++i)
        air_fixed(&p->c, i, p->fixed+i);
    for (j = 0; j < AIR_FIXED; ++j) {
        for (i = 0; i < m; ++i)
            p->a[i] = p->fixed[i].v[j];
        coefficients(p, m);
        evaluate(p, m, 8*m);
        for (i = 0; i < 8*m; ++i)
            p->fixed[i].v[j] = p->a[i];
    }
    return 1;
}

/* Divide on the even positions of the full coset. These are the
   points of a coset of size 8m. No divisor vanishes there. */
static AirError divide_constraints(Prover *p, ZkE alpha)
{
    unsigned i, j, m = p->c.shape.m, n = p->c.shape.n;
    ZkFp inverse[8];
    if (!extend_fixed(p))
        return AIR_MEMORY;
    p->division = space(p, 8*m, sizeof(ZkE));
    if (!p->division)
        return AIR_MEMORY;
    air_powers(p->powers, alpha, AIR_IDENTITIES);
    for (i = 0; i < 8; ++i) {
        ZkFp t = zk_pow(air_point(n, 0, 2*i), m);
        if (!zk_inv(zk_fsub(t, (ZkFp){1}), &inverse[i]))
            return AIR_DENOMINATOR;
    }
    for (i = 0; i < 8*m; ++i) {
        unsigned pos = 2*i, next = (pos+16)%n;
        AirEval a = air_eval(&p->c, p->fixed+i, p->main+pos, p->main+next,
                             p->aux+pos, p->aux+next, p->pole, p->powers);
        if (a.failed)
            return AIR_CONSTRAINT;
        p->division[i] = zk_scale(a.value, inverse[i%8]);
        ++p->work.checks;
        p->work.identities += a.count;
    }
    for (j = 0; j < 2; ++j) {
        for (i = 0; i < 8*m; ++i)
            p->a[i] = *coord(p->division+i, j);
        coefficients(p, 8*m);
        for (i = 0; i < 8*m; ++i)
            *coord(p->division+i, j) = zk_fmul(p->a[i], p->unshift[i]);
    }
    for (i = AIR_PARTS*m; i < 8*m; ++i)
        if (p->division[i].a.v || p->division[i].b.v)
            return AIR_QUOTIENT;
    return AIR_OK;
}

static AirError mask_parts(Prover *p)
{
    unsigned i, j, k, m = p->c.shape.m, n = p->c.shape.n;
    p->parts = space(p, n, sizeof(AirParts));
    if (!p->parts)
        return AIR_MEMORY;
    for (j = 0; j < AIR_MASKED; ++j) {
        for (k = 0; k < 2; ++k) {
            for (i = 0; i < m; ++i) {
                if (j == AIR_PARTS) {
                    if (!sample(p, p->a+i) || !sample(p, p->a+m+i))
                        return AIR_ENTROPY;
                } else {
                    ZkFp random = {0};
                    p->a[i] = *coord(p->division+j*m+i, k);
                    if (j+1 < AIR_PARTS) {
                        ZkFp *next = coord(p->division+(j+1)*m+i, k);
                        if (!sample(p, &random))
                            return AIR_ENTROPY;
                        *next = zk_fsub(*next, random);
                    }
                    p->a[m+i] = random;
                }
            }
            evaluate(p, 2*m, n);
            for (i = 0; i < n; ++i)
                *coord(&p->parts[i].q[j], k) = p->a[i];
        }
    }
    return AIR_OK;
}

static unsigned char *write_span(Prover *p, size_t n)
{
    unsigned char *out;
    if (n > p->c.shape.bytes-p->used)
        return NULL;
    out = p->data+p->used;
    p->used += n;
    return out;
}

static AirError commit_tree(Prover *p, unsigned id, const void *rows, size_t stride)
{
    unsigned char data[AIR_ROW_BYTES];
    unsigned n = p->c.shape.n, width = air_width(id);
    unsigned i, size = n >> (id <= 2 ? 0 : id-2), height = 1;
    Tree *t = &p->tree[id];
    t->count = size;
    t->stride = stride;
    t->rows = rows;
    t->nodes = space(p, 2*size, sizeof(ZkDigest));
    t->salts = space(p, size, sizeof(ZkSalt));
    if (!t->nodes || !t->salts)
        return AIR_MEMORY;
    for (i = 0; i < size; ++i) {
        if (!entropy(p, t->salts[i].bytes, 64))
            return AIR_ENTROPY;
        air_serialize(id, t->rows+i*stride, data);
        t->nodes[size+i] = air_leaf(n, id, i, t->salts+i, data, width);
        ++p->work.leaves;
    }
    while (size > 1) {
        size /= 2;
        for (i = 0; i < size; ++i) {
            unsigned child = 2*(size+i);
            t->nodes[size+i] = air_parent(n, id, i, height, t->nodes[child], t->nodes[child+1]);
        }
        ++height;
    }
    if (id) {
        unsigned char *root = write_span(p, 32);
        if (!root)
            return AIR_LENGTH;
        memcpy(root, t->nodes[1].bytes, 32);
        air_bind(&p->transcript, id, t->nodes[1]);
    }
    return AIR_OK;
}

static int open_row(Prover *p, unsigned id, unsigned i)
{
    const Tree *t = &p->tree[id];
    unsigned width = air_width(id), index = i+t->count;
    unsigned char *data = write_span(p, 64+width);
    if (!data || i >= t->count)
        return 0;
    memcpy(data, t->salts[i].bytes, 64);
    air_serialize(id, t->rows+i*t->stride, data+64);
    while (index > 1) {
        data = write_span(p, 32);
        if (!data)
            return 0;
        memcpy(data, t->nodes[index^1].bytes, 32);
        index /= 2;
    }
    ++p->work.openings;
    return 1;
}

static AirError openings(Prover *p)
{
    unsigned serial, n = p->c.shape.n;
    for (serial = 0; serial < AIR_QUERIES; ++serial) {
        unsigned i = air_query(n, p->seal, serial), tree, j;
        for (tree = 0; tree <= 2; ++tree) {
            if (!open_row(p, tree, i) || !open_row(p, tree, i+n/2))
                return AIR_LENGTH;
            if (tree < 2 && (!open_row(p, tree, (i+16)%n) ||
                             !open_row(p, tree, (i+n/2+16)%n)))
                return AIR_LENGTH;
        }
        for (j = 1; j < p->c.shape.rounds; ++j) {
            unsigned half = n >> (j+1);
            i %= half;
            if (!open_row(p, j+2, i) || !open_row(p, j+2, i+half))
                return AIR_LENGTH;
        }
    }
    return p->used == p->c.shape.bytes ? AIR_OK : AIR_LENGTH;
}

static AirError fold_layers(Prover *p)
{
    unsigned char *constant;
    unsigned n = p->c.shape.n, r = p->c.shape.rounds, j, i;
    ZkE lambda, last;
    if (!air_coin(&p->transcript, AIR_LAMBDA, 0, &lambda))
        return AIR_COIN;
    p->layers[0] = space(p, n, sizeof(ZkE));
    if (!p->layers[0])
        return AIR_MEMORY;
    air_powers(p->powers, lambda, AIR_BATCH+1);
    for (i = 0; i < n; ++i)
        p->layers[0][i] = air_batch(p->main+i, p->aux+i, p->parts+i, p->powers);
    for (j = 0; j < r; ++j) {
        unsigned half = n >> (j+1);
        ZkE t, *row = p->layers[j];
        AirError e;
        if (!air_coin(&p->transcript, AIR_ROUND_COIN, j, &t))
            return AIR_COIN;
        p->layers[j+1] = space(p, half, sizeof(ZkE));
        if (!p->layers[j+1])
            return AIR_MEMORY;
        for (i = 0; i < half; ++i)
            p->layers[j+1][i] = zk_fold(row[i], row[i+half], air_point(n, j, i), t);
        p->work.folds += half;
        if (j+1 < r) {
            e = commit_tree(p, j+3, p->layers[j+1], sizeof(ZkE));
            if (e)
                return e;
        }
    }
    last = p->layers[r][0];
    for (i = 1; i < (n >> r); ++i)
        if (!zk_equal(last, p->layers[r][i]))
            return AIR_FINAL;
    constant = write_span(p, 16);
    if (!constant)
        return AIR_LENGTH;
    zk_encode_e(constant, last);
    p->seal = air_seal(&p->transcript, last);
    return openings(p);
}

static AirError start_work_proof(Prover *p, const unsigned char *public_bytes, size_t n)
{
    ZkDigest digest = zk_raw_hash(public_bytes, (ZkLength){n});
    unsigned char *header = write_span(p, AIR_HEADER_BYTES);
    if (!header)
        return AIR_LENGTH;
    air_header(header, &p->c.shape);
    p->transcript = air_begin(&p->c.shape, header, digest, p->tree[0].nodes[1]);
    return AIR_OK;
}

/* The session digest covers the main root, so it comes after the commitment
   and before the first coin. */
static AirError start_session_proof(Prover *p)
{
    AirInitial first;
    AirSessionDigest id;
    unsigned char *header;
    AirError e;
    memset(&id, 0, sizeof(id));
    first.digest = p->tree[0].nodes[1];
    e = p->session->digest(p->session->context, &first, &id);
    if (e)
        return e;
    header = write_span(p, AIR_HEADER_BYTES);
    if (!header)
        return AIR_LENGTH;
    air_session_header(header, &p->c.shape);
    air_session_begin(&p->c.shape, header, &id, &p->tree[0].nodes[1], &p->transcript);
    return AIR_OK;
}

static AirError main_tree(Prover *p)
{
    unsigned char public_bytes[AIR_PUBLIC_CAP];
    size_t n;
    AirError e = air_encode(&p->c.public, public_bytes, sizeof(public_bytes), &n);
    if (!e)
        e = extend_main(p);
    if (!e)
        e = commit_tree(p, 0, p->main, sizeof(*p->main));
    if (!e)
        e = p->session ? start_session_proof(p) : start_work_proof(p, public_bytes, n);
    if (e)
        return e;
    if (!air_coin(&p->transcript, AIR_POLE, 0, &p->pole))
        return AIR_COIN;
    return AIR_OK;
}

static AirError lookup_tree(Prover *p)
{
    AirError e = extend_lookup(p);
    if (!e)
        e = commit_tree(p, 1, p->aux, sizeof(*p->aux));
    return e;
}

static AirError parts_tree(Prover *p)
{
    AirError e = mask_parts(p);
    if (!e)
        e = commit_tree(p, 2, p->parts, sizeof(*p->parts));
    return e;
}

static AirError prove_rows(Prover *p, const AirWitness *w)
{
    AirFault where;
    ZkE alpha;
    AirError e;
    if (!setup(p))
        return AIR_MEMORY;
    e = air_trace_session(&p->c, w, p->session ? p->session->links : NULL, p->trace,
                          &p->work.trace);
    if (!e)
        e = main_tree(p);
    if (!e)
        e = air_lookup(&p->c, p->trace, p->pole, p->lookup, &where);
    if (!e)
        e = air_audit(&p->c, p->trace, p->lookup, p->pole, &where);
    if (!e)
        e = lookup_tree(p);
    if (!e && !air_coin(&p->transcript, AIR_ALPHA, 0, &alpha))
        e = AIR_COIN;
    if (!e)
        e = divide_constraints(p, alpha);
    if (!e)
        e = parts_tree(p);
    if (!e)
        e = fold_layers(p);
    return e;
}

/* session is NULL for an S9 proof. A session always has tags, also when the
   count is zero: without them the relation would be the S9 relation. */
static AirError prove_session(const AirStatement *s, const AirWitness *w,
                              const AirSession *session, AirInitial *first,
                              AirProof *out, AirWork *work, AirSource *source)
{
    Prover *p;
    AirError e;
    if (!s || !w || !first || !out || !work || !source ||
        (session && (!session->tags || !session->digest)))
        return AIR_ARGUMENT;
    p = calloc(1, sizeof(*p));
    if (!p)
        return AIR_MEMORY;
    p->source = source;
    p->session = session;
    e = air_compile_session(s, session ? session->tags : NULL, &p->c);
    if (!e)
        e = prove_rows(p, w);
    if (!e) {
        first->digest = p->tree[0].nodes[1];
        *out = (AirProof){p->data, p->used};
        *work = p->work;
        p->data = NULL;
    }
    release_prover(p);
    return e;
}

#ifdef KILN_AIR_TEST
static AirError prove_with(const AirStatement *s, const AirWitness *w,
                           AirInitial *first, AirProof *out, AirWork *work,
                           AirSource *source)
{
    return prove_session(s, w, NULL, first, out, work, source);
}
#endif

static AirError prove_random(const AirStatement *s, const AirWitness *w,
                             const AirSession *session, AirInitial *first,
                             AirProof *out, AirWork *work)
{
    AirSource source = {0};
    AirProof proof = {0};
    AirInitial root;
    AirWork cost;
    AirError e;
    if (!s || !w || !first || !out || !work)
        return AIR_ARGUMENT;
    source.file = fopen("/dev/urandom", "rb");
    if (!source.file)
        return AIR_ENTROPY;
    e = prove_session(s, w, session, &root, &proof, &cost, &source);
    if (fclose(source.file) && !e)
        e = AIR_ENTROPY;
    if (e) {
        free(proof.data);
        return e;
    }
    *first = root;
    *out = proof;
    *work = cost;
    return AIR_OK;
}

AirError air_prove(const AirStatement *s, const AirWitness *w, AirInitial *first,
                   AirProof *out, AirWork *work)
{
    return prove_random(s, w, NULL, first, out, work);
}

AirError air_prove_session(const AirStatement *s, const AirWitness *w,
                           const AirTags *tags, const AirBlinders *links,
                           AirDigestOf digest, void *context,
                           AirInitial *first, AirProof *out, AirWork *work)
{
    AirSession session;
    session.tags = tags;
    session.links = links;
    session.digest = digest;
    session.context = context;
    return prove_random(s, w, &session, first, out, work);
}

/* Transient host input only. Do not read the build tree or start a tool. */
static AirError read_witness(AirWitness *w, const AirStatement *s)
{
    AirFiles index;
    unsigned i;
    AirError e = air_match_plan(s, &w->graph, &index);
    if (e)
        return e;
    for (i = 0; i < 4; ++i)
        if (fread(w->blind[i].bytes, 1, 32, stdin) != 32)
            return AIR_LENGTH;
    for (i = 0; i < AIR_CACHE_SLOTS; ++i) {
        AirEntry *v = &w->cache[i];
        int byte = fgetc(stdin);
        if (byte == EOF)
            return AIR_LENGTH;
        if (byte > 1)
            return AIR_WITNESS;
        v->valid = byte;
        if (fread(v->snapshot.bytes, 1, 32, stdin) != 32 ||
            fread(v->binding.bytes, 1, 32, stdin) != 32)
            return AIR_LENGTH;
    }
    for (i = 0; i < index.files; ++i) {
        unsigned char le[4];
        AirFile *file = &w->file[i];
        if (fread(le, 1, 4, stdin) != 4)
            return AIR_LENGTH;
        file->n = zk_read(le);
        if (file->n > AIR_FILE_MAX || (s->options.mode == AIR_DIGEST && file->n != 32))
            return AIR_FILE;
        if (fread(file->bytes, 1, file->n, stdin) != file->n)
            return AIR_LENGTH;
    }
    if (fread(w->visits, 1, 4*index.jobs, stdin) != 4*index.jobs ||
        fgetc(stdin) != EOF || ferror(stdin))
        return AIR_LENGTH;
    return AIR_OK;
}

int air_prove_input(const BuildGraph *graph)
{
    AirStatement s;
    AirWitness w = {0};
    AirInitial first;
    AirProof proof;
    AirWork work;
    Digest root;
    AirError e = air_read_public(&s);
    int ok;
    w.graph = *graph;
    if (!e)
        e = read_witness(&w, &s);
    if (!e)
        e = air_prove(&s, &w, &first, &proof, &work);
    if (e)
        return air_refuse(e);
    air_hex(first.digest, &root);
    ok = fwrite(proof.data, 1, proof.n, stdout) == proof.n && !fflush(stdout);
    free(proof.data);
    return ok && fprintf(stderr, "%s\n", root.hex) == 65 && !fflush(stderr) ? 0 : 2;
}
