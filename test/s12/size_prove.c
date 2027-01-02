/* ONE session prover in a process of its own, on a witness that is ready in memory.
     size-prove plan CASE                    ROWS PADDED PROOF_BYTES, and no proof
     size-prove prove CASE STATEMENT PROOF   one proof, and the two files for langc verify
     size-prove table                        R1 to R8 and R10: the sizes of each CASE, and no proof
     size-prove files-test BUILD             check publication with small files, and no proof
   CASE is 1 to 8, the number of actions that read one source and have no environment,
   or `diamond`, the graph of test/air_case.h. No tool, no store, no cache and no lock.
   The prover does not verify its proof here. Exit: 0, 1 for a refusal or a different
   size, 2 for usage or a file. */
#define _DEFAULT_SOURCE 1
#include "../air_case.h"
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>

enum { STATEMENT_CAP = 12 + 32 + 4 + AIR_PUBLIC_CAP + 4 + 32*BUILD_SLOTS + 4 + 32, TEMP_CAP = 1024 };

enum { DIAMOND = BUILD_SLOTS + 1, DIAMOND_FILES = 6 };

typedef struct {
    AirTags tags;
    AirBlinders links;
    unsigned char bytes[STATEMENT_CAP];
    size_t n; /* the root is the last 32 bytes */
    ZkDigest digest;
} Claim;

/* The used rows and the padded rows of a circuit, and the bytes of its proof. */
typedef struct {
    unsigned used, padded;
    unsigned long bytes;
} Size;

/* The size table of docs/SESSION.md, for 1 to 8 actions. Then the diamond. */
static const Size sizes[DIAMOND] = {
    {459, 512, 7055760},
    {624, 1024, 7139760},
    {839, 1024, 7139760},
    {1004, 1024, 7139760},
    {1170, 2048, 7227856},
    {1335, 2048, 7227856},
    {1550, 2048, 7227856},
    {1715, 2048, 7227856},
    {1232, 2048, 7227856}
};

static AirStatement s;
static AirWitness w;
static AirOptions o;
static Claim session;

static int random_bytes(void *out, size_t n)
{
    FILE *in = fopen("/dev/urandom", "rb");
    int ok = in && fread(out, 1, n, in) == n;
    if (in)
        fclose(in);
    return ok;
}

/* Mode 0: a file is the digest of its content. */
static void digest_files(unsigned count)
{
    unsigned i;
    o.mode = AIR_DIGEST;
    for (i = 0; i < count; ++i) {
        ZkDigest d = zk_raw_hash(w.file[i].bytes, (ZkLength){w.file[i].n});
        memcpy(w.file[i].bytes, d.bytes, 32);
        w.file[i].n = 32;
    }
}

/* N actions that read one source and have no environment. */
static void fan(unsigned n)
{
    BuildGraph *g = &w.graph;
    unsigned i;
    example(&w, &o, 1);
    memset(o.step, 0, sizeof(o.step));
    memset(w.visits, 0, sizeof(w.visits));
    g->workers = g->worker_cap = g->count = g->capacity = n;
    for (i = 0; i < n; ++i) {
        BuildRule *rule = g->rule + i;
        if (i)
            memcpy(rule, g->rule, sizeof(*rule));
        snprintf(rule->outputs->path, sizeof(rule->outputs->path), "obj/%u", i);
        rule->cmd.args[1].loc = rule->outputs[0];
        rule->cmd.envc = 0;
        o.step[i].decision = AIR_RUN;
    }
    for (i = 0; i < 2*n; ++i) {
        w.visits[2*i] = i < n ? '+' : '-';
        w.visits[2*i + 1] = (char)('0' + i%n);
    }
    for (i = 0; i < 1 + n; ++i) {
        w.file[i].bytes[0] = 'F';
        w.file[i].bytes[1] = (unsigned char)i;
        w.file[i].n = 2;
    }
    digest_files(1 + n);
}

/* 4 actions and 2 sources. Each action has LANG=C. */
static void diamond(void)
{
    example(&w, &o, 1);
    digest_files(DIAMOND_FILES);
}

static AirError tags_of(const AirReceipt *r, unsigned n)
{
    unsigned i;
    session.tags.count = session.links.count = n;
    if (!random_bytes(session.links.blind, n*sizeof(session.links.blind[0])))
        return AIR_ENTROPY;
    for (i = 0; i < n; ++i)
        air_link_tag(&session.links.blind[i], &r->binding[i], &session.tags.tag[i]);
    return AIR_OK;
}

static unsigned char *put(unsigned char *p, const void *from, size_t n)
{
    memcpy(p, from, n);
    return p + n;
}

static unsigned char *put_word(unsigned char *p, size_t n)
{
    unsigned i;
    for (i = 0; i < 4; ++i)
        p[i] = (unsigned char)(n >> 8*i);
    return p + 4;
}

/* The statement of docs/SESSION.md with no link. The prover gives the root later. */
static AirError statement_of(void)
{
    unsigned char *p = put_word(put(session.bytes, "KILNSES1", 8), 1);
    size_t n = 0;
    AirError e;
    if (!random_bytes(p, 32))
        return AIR_ENTROPY;
    p += 32;
    e = air_encode(&s, p + 4, AIR_PUBLIC_CAP, &n);
    p = put_word(p, n) + n;
    p = put_word(p, session.tags.count);
    p = put(p, session.tags.tag, session.tags.count*sizeof(session.tags.tag[0]));
    session.n = (size_t)(put_word(p, 0) + 32 - session.bytes);
    return e;
}

/* The witness, the tags and the statement of a case: 1 to 8 actions, or DIAMOND. */
static AirError ready(unsigned n)
{
    AirReceipt r;
    AirError e;
    if (n == DIAMOND)
        diamond();
    else
        fan(n);
    if (!random_bytes(w.blind, sizeof(w.blind)))
        return AIR_ENTROPY;
    e = air_commit(&w, &o, &s, &r);
    if (!e)
        e = tags_of(&r, w.graph.count);
    return e ? e : statement_of();
}

static AirError size_of(Size *out)
{
    AirCircuit *c = malloc(sizeof(*c));
    AirError e = c ? air_compile_session(&s, &session.tags, c) : AIR_MEMORY;
    if (!e) {
        out->used = c->shape.used;
        out->padded = c->shape.m;
        out->bytes = (unsigned long)c->shape.bytes;
    }
    free(c);
    return e;
}

static int same(const Size *a, const Size *b)
{
    return a->used == b->used && a->padded == b->padded && a->bytes == b->bytes;
}

/* One line of the size table for each number of actions. The diamond has no line. */
static int table(void)
{
    unsigned n, different = 0;
    for (n = 1; n <= DIAMOND; ++n) {
        const Size *want = &sizes[n - 1];
        Size size;
        AirError e = ready(n);
        if (!e)
            e = size_of(&size);
        if (e)
            return air_refuse(e);
        if (n != DIAMOND)
            printf("| %u | %u | %u | %lu |\n", n, size.used, size.padded, size.bytes);
        if (!same(&size, want)) {
            ++different;
            fprintf(stderr, "size-prove: R%u is different: %u %u %lu and not %u %u %lu\n",
                    n == DIAMOND ? 10 : n, size.used, size.padded, size.bytes, want->used, want->padded,
                    want->bytes);
        }
    }
    return fflush(stdout) || ferror(stdout) ? 2 : different != 0;
}

static AirError seal(void *context, const AirInitial *first, AirSessionDigest *out)
{
    (void)context;
    memcpy(session.bytes + session.n - 32, first->digest.bytes, 32);
    session.digest = zk_raw_hash(session.bytes, (ZkLength){session.n});
    out->digest = session.digest;
    return AIR_OK;
}

/* Before creating either temporary, distinguish missing names from regular
   files that a later run replaces. Never follow an output symlink. */
static int previous(const char *path, struct stat *st)
{
    if (lstat(path, st))
        return errno == ENOENT ? 0 : -1;
    return S_ISREG(st->st_mode) ? 1 : -1;
}

/* On success the caller owns exactly TEMP. */
static int prepare(char *temp, const char *path, const void *head, size_t head_n,
                   const void *body, size_t n)
{
    int fd, ok, length = snprintf(temp, TEMP_CAP, "%s.XXXXXX", path);
    FILE *out;
    if (length <= 0 || length >= TEMP_CAP || (fd = mkstemp(temp)) < 0)
        return 0;
    out = fdopen(fd, "wb");
    if (out) {
        ok = fwrite(head, 1, head_n, out) == head_n && fwrite(body, 1, n, out) == n;
        ok = !fclose(out) && ok;
    } else {
        close(fd);
        ok = 0;
    }
    if (!ok)
        unlink(temp);
    return ok;
}

/* A new name must still be absent. This also catches two spellings of the
   same new path. A rename consumes its temporary. */
static int publish(char *temp, const char *path, int replace)
{
    if (!replace)
        return !link(temp, path);
    if (rename(temp, path))
        return 0;
    temp[0] = 0;
    return 1;
}

/* Keep the old statement until the proof has its name too. A hard link
   gives us a backup without removing the old name or replacing a neighbor. */
static int publish_pair(char *a, const char *statement, int s_exists,
                        char *b, const char *proof, int p_exists)
{
    char backup[TEMP_CAP + 4];
    int changed, ok;
    if (s_exists) {
        snprintf(backup, sizeof(backup), "%s.old", a);
        if (link(statement, backup))
            return 0;
    }
    changed = publish(a, statement, s_exists);
    ok = changed && publish(b, proof, p_exists);
    if (changed && !ok) {
        if (!s_exists)
            unlink(statement);
        else if (rename(backup, statement))
            fprintf(stderr, "size-prove: previous statement saved at %s\n", backup);
    } else if (s_exists)
        unlink(backup);
    return ok;
}

/* Both files are complete before publication. The caller owns both output
   names. A kill between publications can still leave a mixed pair. */
static int files_of(const char *statement, const char *proof, const AirProof *made)
{
    unsigned char head[48];
    char a[TEMP_CAP], b[TEMP_CAP];
    struct stat s_old, p_old;
    int s_exists = previous(statement, &s_old), p_exists = previous(proof, &p_old);
    int ok = 0;
    if (s_exists < 0 || p_exists < 0 || !strcmp(statement, proof) ||
        (s_exists && p_exists && s_old.st_dev == p_old.st_dev && s_old.st_ino == p_old.st_ino))
        return 0;
    put_word(put(put_word(put(head, "KILNPRF1", 8), 1), session.digest.bytes, 32), made->n);
    if (!prepare(a, statement, session.bytes, session.n, "", 0))
        return 0;
    if (prepare(b, proof, head, sizeof(head), made->data, made->n)) {
        ok = publish_pair(a, statement, s_exists, b, proof, p_exists);
        if (b[0])
            unlink(b);
    }
    if (a[0])
        unlink(a);
    return ok;
}

/* No prover is needed for the file checks. The statement is one byte, and
   the proof is one byte after the 48-byte header. */
static int file_is(const char *name, const void *want, size_t n)
{
    unsigned char bytes[50];
    FILE *in = fopen(name, "rb");
    int ok = in && fread(bytes, 1, sizeof(bytes), in) == n && feof(in) && !memcmp(bytes, want, n);
    return in && !fclose(in) && ok;
}

static int files_test(void)
{
    char dir[] = "size-files.XXXXXX";
    char next[] = "next", missing[] = "missing";
    unsigned char byte = 'p', want[49] = "KILNPRF1\1";
    AirProof made = {&byte, 1};
    FILE *marker;
    int kept, pair, replaced, separate, unchanged, restored;
    EXPECT(mkdtemp(dir) && !chdir(dir));
    marker = fopen("proof.tmp", "wb");
    EXPECT(marker && fputc('m', marker) == 'm' && !fclose(marker));
    session.bytes[0] = 's';
    session.n = 1;
    want[44] = 1;
    want[48] = byte;
    kept = !files_of("absent/statement", "proof", &made) && file_is("proof.tmp", "m", 1);
    pair = files_of("p.tmp", "p", &made) && file_is("p.tmp", "s", 1) && file_is("p", want, sizeof(want));
    separate = !files_of("same", "./same", &made) && access("same", F_OK);
    session.bytes[0] = 't';
    byte = want[48] = 'q';
    replaced = files_of("statement", "proof", &made) && file_is("proof.tmp", "m", 1)
            && files_of("p.tmp", "p", &made) && file_is("p.tmp", "t", 1) && file_is("p", want, sizeof(want));
    session.bytes[0] = 'u';
    unchanged = !files_of("statement", ".", &made) && file_is("statement", "t", 1)
             && !files_of("proof", "proof", &made) && file_is("proof", want, sizeof(want));
    /* The second rename fails after the first one succeeded. */
    EXPECT(!link("proof.tmp", next));
    restored = !publish_pair(next, "statement", 1, missing, "proof", 1)
            && file_is("statement", "t", 1) && file_is("proof", want, sizeof(want));
    unlink("statement");
    unlink("proof");
    unlink("proof.tmp");
    unlink("p");
    unlink("p.tmp");
    unlink("same");
    EXPECT(!chdir("..") && !rmdir(dir));
    printf("size files: neighbor %d, pair %d, distinct %d, replace %d, preserve %d, restore %d\n",
           kept, pair, separate, replaced, unchanged, restored);
    return !(kept && pair && separate && replaced && unchanged && restored);
}

static int prove(const char *statement, const char *proof)
{
    AirInitial first;
    AirProof made;
    AirWork work;
    AirError e = air_prove_session(&s, &w, &session.tags, &session.links, seal, NULL, &first,
                                   &made, &work);
    int ok;
    if (e)
        return air_refuse(e);
    ok = files_of(statement, proof, &made);
    free(made.data);
    return ok ? 0 : 2;
}

/* 1 to 8 or DIAMOND. 0: WORD is no case. */
static unsigned case_of(const char *word)
{
    unsigned n = strlen(word) == 1 ? (unsigned)(word[0] - '0') : 0;
    if (!strcmp(word, "diamond"))
        return DIAMOND;
    return n <= BUILD_SLOTS ? n : 0;
}

int main(int argc, char **argv)
{
    unsigned n = argc > 2 ? case_of(argv[2]) : 0;
    int plan = argc == 3 && !strcmp(argv[1], "plan");
    Size size;
    AirError e;
    if (argc == 2 && !strcmp(argv[1], "table"))
        return table();
    if (argc == 3 && !strcmp(argv[1], "files-test"))
        return chdir(argv[2]) ? 2 : files_test();
    if (!n || (!plan && (argc != 5 || strcmp(argv[1], "prove")))) {
        fprintf(stderr, "usage: size-prove plan CASE | size-prove prove CASE STATEMENT PROOF | size-prove table | size-prove files-test BUILD\n"
                        "CASE: 1 to 8, or diamond\n");
        return 2;
    }
    e = ready(n);
    if (!e && plan)
        e = size_of(&size);
    if (e)
        return air_refuse(e);
    if (!plan)
        return prove(argv[3], argv[4]);
    printf("%u %u %lu\n", size.used, size.padded, size.bytes);
    return fflush(stdout) || ferror(stdout) ? 2 : 0;
}
