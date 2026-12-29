/* Check one session proof file against one session statement file. The file
   formats and the order of the checks are those of docs/SESSION.md. Each of the
   two files is read one time, and all checks use those bytes. With --record this
   part also writes the record of an accepted session. The last part gives the
   session line of build --session. */
#define _POSIX_C_SOURCE 200809L
#include "air_internal.h"
#include "database.h"
#include "runtime.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum {
    SV_LINK_BYTES = 72,
    SV_RECORD_BYTES = 392,
    SV_STATEMENT_CAP = 88 + AIR_PUBLIC_CAP + (32 + SV_LINK_BYTES)*BUILD_SLOTS,
    SV_PROOF_CAP = 48 + AIR_PROOF_CAP,
    SV_REPLY_BYTES = 320 /* the longest reply has 228 bytes and its zero byte */
};

typedef enum {
    SV_OK, SV_FILE, SV_LENGTH, SV_FORMAT, SV_PLAN, SV_STATEMENT,
    SV_LINK_MISSING, SV_LINK_WRONG, SV_LINK_UNKNOWN, SV_REPLAY, SV_PROOF, SV_RECORD
} SvCode;

typedef struct { unsigned char *p; size_t n; } SvBytes;
typedef struct { const unsigned char *p; size_t left; } SvCursor;

/* One link of a statement. All fields are those of the maker. */
typedef struct {
    ZkDigest run, session;
    uint32_t slot;
} SvLink;

typedef struct {
    ZkDigest run;
    AirStatement plan;
    AirTags tags;    /* by representative */
    unsigned linked; /* bit i is set if link[i] is the link of slot i */
    SvLink link[BUILD_SLOTS];
    AirInitial root;
    AirSessionDigest digest; /* of all bytes of the file */
} SvStatement;

typedef struct {
    ZkDigest session;
    const unsigned char *bytes;
    size_t n;
} SvProof;

/* The record of an accepted session. */
typedef struct {
    ZkDigest run, session;
    uint32_t decision[BUILD_SLOTS];
    ZkDigest tag[BUILD_SLOTS]; /* by slot */
} SvRecord;

typedef struct {
    SvBytes statement_file, proof_file;
    SvStatement statement;
    SvProof proof;
    AirError detail; /* AIR_OK gives null in the reply */
} SvWork;

static const char *code_text(SvCode code)
{
    static const char *const names[] = {
        "OK", "SESSION_FILE", "SESSION_LENGTH", "SESSION_FORMAT", "SESSION_PLAN",
        "SESSION_STATEMENT", "SESSION_LINK_MISSING", "SESSION_LINK_WRONG",
        "SESSION_LINK_UNKNOWN", "SESSION_REPLAY", "SESSION_PROOF", "SESSION_RECORD"
    };
    return names[code];
}

/* Fill the buffer or stop at the end of the file. */
static int read_up_to(int fd, size_t size, SvBytes *out)
{
    ssize_t got = 1;
    out->p = malloc(size);
    if (!out->p)
        return 0;
    while (got && out->n < size) {
        got = read(fd, out->p + out->n, size - out->n);
        if (got < 0 && errno != EINTR)
            return 0;
        out->n += got > 0 ? (size_t)got : 0;
    }
    return 1;
}

/* Open without waiting for a pipe writer, and test the open descriptor. The
   byte after the cap shows that a file is too long. */
static int read_file(const char *path, size_t cap, SvBytes *out)
{
    struct stat st;
    int ok, fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return 0;
    ok = !fstat(fd, &st) && S_ISREG(st.st_mode) && read_up_to(fd, cap + 1, out);
    close(fd);
    return ok;
}

static const unsigned char *take(SvCursor *c, size_t n)
{
    const unsigned char *field = c->p;
    if (n > c->left)
        return NULL;
    c->p += n;
    c->left -= n;
    return field;
}

static SvCode take_word(SvCursor *c, uint32_t *out)
{
    const unsigned char *p = take(c, 4);
    if (!p)
        return SV_LENGTH;
    *out = zk_read(p);
    return SV_OK;
}

static SvCode take_digest(SvCursor *c, ZkDigest *out)
{
    const unsigned char *p = take(c, 32);
    if (!p)
        return SV_LENGTH;
    memcpy(out->bytes, p, 32);
    return SV_OK;
}

/* The magic and the version start both files. */
static SvCode take_heading(SvCursor *c, const char *magic)
{
    const unsigned char *p = take(c, 8);
    uint32_t version = 0;
    if (!p)
        return SV_LENGTH;
    if (memcmp(p, magic, 8))
        return SV_FORMAT;
    if (take_word(c, &version))
        return SV_LENGTH;
    return version == 1 ? SV_OK : SV_FORMAT;
}

/* `verify ROOT` refuses a statement in air_decode or in air_shape. Use both,
   so that the detail is the same. */
static SvCode take_plan(SvCursor *c, AirStatement *s, AirError *detail)
{
    AirShape shape;
    const unsigned char *p;
    uint32_t n = 0;
    if (take_word(c, &n) || n > AIR_PUBLIC_CAP)
        return SV_LENGTH;
    p = take(c, n);
    if (!p)
        return SV_LENGTH;
    *detail = air_decode(p, n, s);
    if (!*detail)
        *detail = air_shape(s, &shape);
    if (*detail)
        return SV_PLAN;
    return s->options.mode == AIR_DIGEST ? SV_OK : SV_FORMAT;
}

static unsigned representatives(const BuildGraph *g)
{
    unsigned i, n = 0;
    for (i = 0; i < g->count; ++i)
        n += g->key[i] == i;
    return n;
}

/* The test of the count also keeps it in the bounds of the tag array. */
static SvCode take_tags(SvCursor *c, const BuildGraph *g, AirTags *tags)
{
    uint32_t i, count = 0;
    if (take_word(c, &count))
        return SV_LENGTH;
    if (!count || count > BUILD_SLOTS || count != representatives(g))
        return SV_FORMAT;
    if (c->left < 32*(size_t)count)
        return SV_LENGTH;
    tags->count = count;
    for (i = 0; i < count; ++i)
        take_digest(c, &tags->tag[i]);
    return SV_OK;
}

/* All links are one field. Its full length comes before the first value. */
static SvCode take_links(SvCursor *c, SvStatement *s)
{
    const unsigned char *p;
    uint32_t i, count = 0, next = 0;
    if (take_word(c, &count) || count > BUILD_SLOTS)
        return SV_LENGTH;
    p = take(c, SV_LINK_BYTES*(size_t)count);
    if (!p)
        return SV_LENGTH;
    for (i = 0; i < count; ++i, p += SV_LINK_BYTES) {
        uint32_t slot = zk_read(p), maker = zk_read(p + 68);
        if (slot < next || slot >= BUILD_SLOTS || maker >= BUILD_SLOTS)
            return SV_FORMAT;
        memcpy(s->link[slot].run.bytes, p + 4, 32);
        memcpy(s->link[slot].session.bytes, p + 36, 32);
        s->link[slot].slot = maker;
        s->linked |= 1u << slot;
        next = slot + 1;
    }
    return SV_OK;
}

static SvCode read_statement(const SvBytes *file, SvStatement *s, AirError *detail)
{
    SvCursor c = {file->p, file->n};
    SvCode e = file->n > SV_STATEMENT_CAP ? SV_LENGTH : take_heading(&c, "KILNSES1");
    if (!e)
        e = take_digest(&c, &s->run);
    if (!e)
        e = take_plan(&c, &s->plan, detail);
    if (!e)
        e = take_tags(&c, &s->plan.graph, &s->tags);
    if (!e)
        e = take_links(&c, s);
    if (!e)
        e = take_digest(&c, &s->root.digest);
    if (!e && c.left)
        e = SV_LENGTH;
    if (!e)
        s->digest.digest = zk_raw_hash(file->p, (ZkLength){file->n});
    return e;
}

static SvCode read_proof(const SvBytes *file, SvProof *proof)
{
    SvCursor c = {file->p, file->n};
    uint32_t n = 0;
    SvCode e = file->n > SV_PROOF_CAP ? SV_LENGTH : take_heading(&c, "KILNPRF1");
    if (!e)
        e = take_digest(&c, &proof->session);
    if (!e)
        e = take_word(&c, &n);
    if (!e && (n > AIR_PROOF_CAP || n != c.left))
        e = SV_LENGTH;
    proof->bytes = c.p;
    proof->n = n;
    return e;
}

/* The S9 check permits a hit only in the slot of a representative. */
static SvCode match_links(const SvStatement *s)
{
    unsigned i;
    for (i = 0; i < BUILD_SLOTS; ++i) {
        int hit = s->plan.options.step[i].decision == AIR_HIT;
        int linked = s->linked >> i & 1;
        if (hit != linked)
            return hit ? SV_LINK_MISSING : SV_LINK_WRONG;
    }
    return SV_OK;
}

/* FILE has all SV_RECORD_BYTES. */
static int take_record(const unsigned char *file, SvRecord *out)
{
    SvCursor c = {file + 8, SV_RECORD_BYTES - 8};
    ZkDigest h = zk_raw_hash(file, (ZkLength){SV_RECORD_BYTES - 32});
    unsigned i;
    int ok = !memcmp(file, "KILNUSE1", 8) && !memcmp(file + SV_RECORD_BYTES - 32, h.bytes, 32) &&
             !take_digest(&c, &out->run) && !take_digest(&c, &out->session);
    for (i = 0; ok && i < BUILD_SLOTS; ++i)
        ok = !take_word(&c, &out->decision[i]);
    for (i = 0; ok && i < BUILD_SLOTS; ++i)
        ok = !take_digest(&c, &out->tag[i]);
    return ok;
}

/* A volume that ignores case also opens a file whose name has capitals. Records
   and link entries need the exact lower case name as stored in DIR. */
static SvCode find_name(int dir, const char *name)
{
    struct dirent *p;
    DIR *stream;
    SvCode e;
    int fd = openat(dir, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0)
        return SV_RECORD;
    stream = fdopendir(fd);
    if (!stream) {
        close(fd);
        return SV_RECORD;
    }
    do {
        errno = 0;
        p = readdir(stream);
    } while (p && strcmp(p->d_name, name));
    if (p)
        e = SV_OK;
    else
        e = errno ? SV_RECORD : SV_LINK_UNKNOWN;
    return closedir(stream) ? SV_RECORD : e;
}

/* Read the record with the name RUN in the directory DIR. Only an absent name
   is an unknown maker. A symbolic link is a fault, also if its target is a good
   record. */
static SvCode read_record(int dir, const ZkDigest *run, SvRecord *out)
{
    unsigned char file[SV_RECORD_BYTES];
    unsigned used;
    Digest name;
    FsCode code;
    SvCode e;
    air_hex(*run, &name);
    code = fs_read(dir, name.hex, file, sizeof(file), &used);
    if (code == FS_NOT_FOUND)
        return SV_LINK_UNKNOWN;
    e = find_name(dir, name.hex);
    if (e)
        return e;
    return code == FS_OK && used == sizeof(file) && take_record(file, out) &&
           !memcmp(out->run.bytes, run->bytes, 32) ? SV_OK : SV_RECORD;
}

/* The maker must have run the action. TAG is the link tag of the hit. */
static SvCode check_maker(int dir, const SvLink *l, const ZkDigest *tag)
{
    SvRecord r;
    uint32_t decision;
    SvCode e = read_record(dir, &l->run, &r);
    if (e)
        return e;
    decision = r.decision[l->slot];
    return !memcmp(r.session.bytes, l->session.bytes, 32) &&
           (decision == AIR_RUN || decision == AIR_REPEAT) &&
           !memcmp(r.tag[l->slot].bytes, tag->bytes, 32) ? SV_OK : SV_LINK_WRONG;
}

/* Step 5. A statement has a tag for each representative, and K counts them. The
   directory must open for a statement with no link too. DIR gets its descriptor,
   which the caller closes, or -1. */
static SvCode check_links(const SvStatement *s, const char *record, int *dir)
{
    const BuildGraph *g = &s->plan.graph;
    unsigned i, k = 0;
    SvCode e = SV_OK;
    *dir = -1;
    if (!record)
        return s->linked ? SV_LINK_UNKNOWN : SV_OK;
    *dir = open(record, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (*dir < 0)
        return SV_RECORD;
    for (i = 0; !e && i < g->count; ++i) {
        if (s->linked >> i & 1)
            e = check_maker(*dir, &s->link[i], &s->tags.tag[k]);
        k += g->key[i] == i;
    }
    return e;
}

/* Step 6. The identifier is used also if the record is that of a different
   statement. */
static SvCode check_replay(int dir, const ZkDigest *run)
{
    SvRecord r;
    SvCode e = read_record(dir, run, &r);
    if (e == SV_LINK_UNKNOWN)
        return SV_OK;
    return e ? e : SV_REPLAY;
}

static unsigned char *add_bytes(unsigned char *p, const void *from, size_t n)
{
    memcpy(p, from, n);
    return p + n;
}

static unsigned char *add_word(unsigned char *p, uint32_t n)
{
    zk_word(p, n);
    return p + 4;
}

/* OUT gets all SV_RECORD_BYTES. The tags of S are by representative, and those of
   the record are by slot. */
static void record_bytes(const SvStatement *s, unsigned char *out)
{
    const BuildGraph *g = &s->plan.graph;
    unsigned char *p = add_bytes(out, "KILNUSE1", 8);
    ZkDigest h, tag[BUILD_SLOTS];
    unsigned i, k = 0;
    memset(tag, 0, sizeof(tag));
    p = add_bytes(p, s->run.bytes, 32);
    p = add_bytes(p, s->digest.digest.bytes, 32);
    for (i = 0; i < BUILD_SLOTS; ++i) {
        p = add_word(p, i < g->count ? s->plan.options.step[i].decision : 0);
        if (i < g->count && g->key[i] == i)
            tag[i] = s->tags.tag[k++];
    }
    p = add_bytes(p, tag, sizeof(tag));
    h = zk_raw_hash(out, (ZkLength){SV_RECORD_BYTES - 32});
    add_bytes(p, h.bytes, 32);
}

/* The state of the process before the store of a session. */
typedef struct {
    sigset_t mask;
    struct sigaction size;
} SignalHold;

/* Block each signal that can end the process between the two files. The first
   four below come from a fault of the program, and POSIX gives no result for
   them when they are blocked. SIGXFSZ is ignored, so that a write above the file
   size limit gives a fault and the command goes on. */
static void hold_signals(SignalHold *old)
{
    struct sigaction ignore = {0};
    sigset_t held;
    ignore.sa_handler = SIG_IGN;
    sigemptyset(&ignore.sa_mask);
    sigaction(SIGXFSZ, &ignore, &old->size);
    sigfillset(&held);
    sigdelset(&held, SIGFPE);
    sigdelset(&held, SIGILL);
    sigdelset(&held, SIGSEGV);
    sigdelset(&held, SIGBUS);
    sigdelset(&held, SIGXFSZ);
    sigprocmask(SIG_BLOCK, &held, &old->mask);
}

/* The action comes first, because the handlers of the signals that wait run when
   the mask comes back. */
static void release_signals(const SignalHold *old)
{
    sigaction(SIGXFSZ, &old->size, NULL);
    sigprocmask(SIG_SETMASK, &old->mask, NULL);
}

/* The handler cannot set the mark while the store holds SIGINT, so an interrupt
   that waits counts too. But if SIGINT was blocked before the store, the handler
   does not run after it, and such an interrupt does not count. */
static int stop_held(volatile sig_atomic_t *stop, const sigset_t *mask)
{
    sigset_t waits;
    sigemptyset(&waits);
    sigpending(&waits);
    return *stop || (sigismember(&waits, SIGINT) == 1 && !sigismember(mask, SIGINT));
}

/* A new file with a name that is never a record, as in fs_atomic. */
static int open_temporary(int dir, char *name, size_t size)
{
    int fd = -1;
    unsigned i;
    for (i = 0; i < 128; ++i) {
        snprintf(name, size, ".kiln~%ld.%u", (long)getpid(), i);
        fd = openat(dir, name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd >= 0 || errno != EEXIST)
            break;
    }
    return fd;
}

/* Step 8. linkat fails if the name exists, so the first record stays. The signals
   wait as for the two files of a session, so only a kill or a failed removal can
   leave the temporary file. After an interrupt the caller gives no reply, and the
   code has no use. */
static SvCode store_record(int dir, const SvStatement *s, volatile sig_atomic_t *stop)
{
    unsigned char file[SV_RECORD_BYTES];
    char temp[64];
    SignalHold old;
    Digest name;
    SvCode e = SV_RECORD;
    int fd, ok;
    record_bytes(s, file);
    air_hex(s->run, &name);
    hold_signals(&old);
    fd = open_temporary(dir, temp, sizeof(temp));
    if (fd >= 0) {
        ok = fs_bytes(fd, file, sizeof(file)) == FS_OK && !fchmod(fd, 0600) && !fsync(fd);
        ok = !close(fd) && ok;
        if (ok && !stop_held(stop, &old.mask)) {
            if (!linkat(dir, temp, dir, name.hex, 0))
                e = SV_OK;
            else if (errno == EEXIST)
                e = SV_REPLAY;
        }
        if (unlinkat(dir, temp, 0) || (!e && fsync(dir)))
            e = SV_RECORD;
    }
    release_signals(&old);
    return e;
}

/* The digest in the proof file must be that of the statement bytes. Without
   this test nothing binds the run identifier and the links to the proof. */
static SvCode check_pair(const SvProof *p, const SvStatement *s, const char *record,
                         volatile sig_atomic_t *stop, AirError *detail)
{
    int dir = -1;
    SvCode e;
    if (memcmp(p->session.bytes, s->digest.digest.bytes, 32))
        return SV_STATEMENT;
    e = match_links(s);
    if (!e)
        e = check_links(s, record, &dir);
    if (!e && record)
        e = check_replay(dir, &s->run);
    if (!e) {
        *detail = air_verify_session(&s->plan, &s->tags, &s->digest, &s->root, p->bytes, p->n);
        e = *detail ? SV_PROOF : SV_OK;
    }
    if (!e && record)
        e = store_record(dir, s, stop);
    if (dir >= 0)
        close(dir);
    return e;
}

/* Steps 2 to 8 on the bytes in W. */
static SvCode check_bytes(SvWork *w, const char *record, volatile sig_atomic_t *stop)
{
    SvCode e = read_statement(&w->statement_file, &w->statement, &w->detail);
    if (!e)
        e = read_proof(&w->proof_file, &w->proof);
    return e ? e : check_pair(&w->proof, &w->statement, record, stop, &w->detail);
}

static SvCode check_files(SvWork *w, const char *proof, const char *statement,
                          const char *record, volatile sig_atomic_t *stop)
{
    if (!read_file(statement, SV_STATEMENT_CAP, &w->statement_file) ||
        !read_file(proof, SV_PROOF_CAP, &w->proof_file))
        return SV_FILE;
    return check_bytes(w, record, stop);
}

/* The kiln-verify-v1 object with no LF. S is read only for SV_OK. With no record
   directory no replay can be found. Step 5 refuses each link then, so the count is 0. */
static void reply_text(SvCode code, AirError detail, const SvStatement *s, const char *record,
                       char out[SV_REPLY_BYTES])
{
    const char *quote = detail ? "\"" : "";
    Digest run, session;
    unsigned i, links = 0;
    if (code) {
        snprintf(out, SV_REPLY_BYTES,
                 "{\"schema\":\"kiln-verify-v1\",\"result\":\"Refused\",\"code\":\"%s\","
                 "\"detail\":%s%s%s}", code_text(code), quote,
                 detail ? air_error(detail) : "null", quote);
        return;
    }
    for (i = 0; i < BUILD_SLOTS; ++i)
        links += s->linked >> i & 1;
    air_hex(s->run, &run);
    air_hex(s->digest.digest, &session);
    snprintf(out, SV_REPLY_BYTES,
             "{\"schema\":\"kiln-verify-v1\",\"result\":\"Accepted\",\"run\":\"%s\","
             "\"session\":\"%s\",\"record\":\"%s\",\"links\":%u}",
             run.hex, session.hex, record ? "FirstUse" : "Unchecked", links);
}

/* A reply that cannot be written is not an answer. */
static int written(int status)
{
    return fflush(stdout) || ferror(stdout) ? 2 : status;
}

/* The reply line of the command, and its exit. The line is one call of printf. */
static int put_line(SvCode code, AirError detail, const SvStatement *s, const char *record)
{
    char text[SV_REPLY_BYTES];
    reply_text(code, detail, s, record, text);
    printf("%s\n", text);
    return written(code ? 1 : 0);
}

/* An interrupt before the reply gives no output and the exit 130, also in place of
   a refusal. SIGINT is blocked before the last test of the mark, and there is no
   reply_end: it would let a late interrupt change the exit after the reply. So
   SIGINT stays blocked until the process ends. */
int air_verify_files(const char *proof, const char *statement, const char *record)
{
    Invocation inv = {0};
    SvWork *w = calloc(1, sizeof(*w));
    SvCode e;
    int status = 130;
    if (!w || !file_begin(&inv)) {
        free(w);
        return put_line(SV_FILE, AIR_OK, NULL, record);
    }
    e = check_files(w, proof, statement, record, inv.options.stop);
    reply_begin(NULL);
    if (!*inv.options.stop)
        status = put_line(e, w->detail, &w->statement, record);
    free(w->statement_file.p);
    free(w->proof_file.p);
    free(w);
    return file_end(status);
}

enum {
    /* the two files in base64, and 65536 bytes for the rest */
    MCP_LINE_CAP = 4*((SV_PROOF_CAP + 2)/3) + 4*((SV_STATEMENT_CAP + 2)/3) + 65536
};

/* The one version that a request can have in `_meta`. */
static const char mcp_version[] = "2026-07-28";

/* The first two words of `langc --version`. */
static const char server_info[] = "{\"name\":\"kiln-lang\",\"version\":\"0.0.0\"}";

static const char verify_tool[] =
    "{\"name\":\"verify\",\"description\":\"Check the proof of a kiln-lang session against its "
    "statement. Each argument is a string with the base64 of a file. Write the base64 with no "
    "JSON escapes.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{"
    "\"statement\":{\"type\":\"string\"},\"proof\":{\"type\":\"string\"}},"
    "\"required\":[\"statement\",\"proof\"],\"additionalProperties\":false},"
    "\"annotations\":{\"destructiveHint\":false,\"openWorldHint\":false}}";

static const char wrong_arguments[] =
    "verify takes two arguments, statement and proof. Each one is a string with the base64 of a "
    "file. No other argument is permitted.";

/* The reply to one line. The kinds from MCP_PARSE to MCP_VERSION are errors. */
typedef enum {
    MCP_NONE, MCP_PARSE, MCP_REQUEST, MCP_METHOD, MCP_PARAMS, MCP_MEMORY, MCP_VERSION,
    MCP_PING, MCP_INITIALIZE, MCP_DISCOVER, MCP_LIST, MCP_ARGUMENTS, MCP_VERDICT
} McpKind;

/* The slices are parts of the line. */
typedef struct {
    McpKind kind;
    JsonSlice id;        /* p is NULL for the id null */
    JsonSlice text;      /* the version of the client, for MCP_VERSION */
    const char *version; /* for MCP_INITIALIZE */
    int older;           /* 1 for a reply in the older form */
    SvCode code;         /* for MCP_VERDICT, and the object too */
    char object[SV_REPLY_BYTES];
} McpReply;

typedef struct {
    int older; /* 1 after an accepted `initialize`, for the life of the process */
    const char *record;
    volatile sig_atomic_t *stop;
} McpServer;

enum { RPC_JSONRPC, RPC_METHOD, RPC_ID, RPC_PARAMS, RPC_COUNT };

/* 1 if the token is there and its first byte is in the list. That byte gives the type. */
static int token_is(const JsonSlice *token, const char *first)
{
    return token->p && strchr(first, *token->p);
}

static int token_text(const JsonSlice *token, const char *ascii)
{
    return token->p && json_is(token, ascii);
}

/* As json_members, but a token that is absent or not an object has no members. */
static unsigned object_members(const JsonSlice *token, const char *const *names, unsigned count,
                               JsonSlice *out)
{
    memset(out, 0, count*sizeof(*out));
    return token_is(token, "{") ? json_members(token, names, count, out) : 0;
}

/* MCP_NONE if the line is one request object. Then its members are in M. */
static McpKind read_request(const JsonSlice *line, JsonSlice *m)
{
    static const char *const names[] = {"jsonrpc", "method", "id", "params"};
    /* by JsonCode */
    static const McpKind faults[] = {MCP_NONE, MCP_PARSE, MCP_REQUEST, MCP_MEMORY};
    JsonSlice value;
    McpKind fault = faults[json_check(line->p, line->n, &value)];
    if (fault)
        return fault;
    object_members(&value, names, RPC_COUNT, m);
    return token_text(&m[RPC_JSONRPC], "2.0") && token_is(&m[RPC_METHOD], "\"") &&
           (!m[RPC_ID].p || token_is(&m[RPC_ID], "\"-0123456789")) &&
           (!m[RPC_PARAMS].p || token_is(&m[RPC_PARAMS], "{[")) ? MCP_NONE : MCP_REQUEST;
}

/* The version comes before the capabilities. The server cannot know the necessary fields
   of a version that it does not have. */
static McpKind check_version(const JsonSlice *params, JsonSlice *requested)
{
    static const char *const meta_name[] = {"_meta"};
    static const char *const names[] = {
        "io.modelcontextprotocol/protocolVersion", "io.modelcontextprotocol/clientCapabilities"
    };
    JsonSlice meta, field[2];
    object_members(params, meta_name, 1, &meta);
    object_members(&meta, names, 2, field);
    if (!token_is(&field[0], "\""))
        return MCP_PARAMS;
    if (!json_is(&field[0], mcp_version)) {
        *requested = field[0];
        return MCP_VERSION;
    }
    return token_is(&field[1], "{") ? MCP_NONE : MCP_PARAMS;
}

/* The check of the command line for a server, and its reply in OBJECT. The bytes stay with the
   caller, so only the work is freed. A memory fault is no verdict: the result is 0, and OBJECT
   is not a reply. */
static int check_verdict(const char *record, volatile sig_atomic_t *stop, const SvBytes *statement,
                         const SvBytes *proof, SvCode *code, char object[SV_REPLY_BYTES])
{
    SvWork *w = calloc(1, sizeof(*w));
    AirError detail;
    if (!w)
        return 0;
    w->statement_file = *statement;
    w->proof_file = *proof;
    *code = check_bytes(w, record, stop);
    detail = w->detail;
    reply_text(*code, detail, &w->statement, record, object);
    free(w);
    return detail != AIR_MEMORY;
}

/* The verdict on the bytes of the two strings. They stay in the line. */
static McpKind check_strings(const McpServer *s, JsonSlice *statement, JsonSlice *proof,
                             McpReply *out)
{
    SvBytes file[2];
    if (!base64_decode(statement) || !base64_decode(proof)) {
        out->code = SV_FORMAT;
        reply_text(out->code, AIR_OK, NULL, s->record, out->object);
        return MCP_VERDICT;
    }
    file[0].p = statement->p;
    file[0].n = statement->n;
    file[1].p = proof->p;
    file[1].n = proof->n;
    return check_verdict(s->record, s->stop, &file[0], &file[1], &out->code, out->object) ?
           MCP_VERDICT : MCP_MEMORY;
}

static McpKind call_tool(const McpServer *s, const JsonSlice *params, McpReply *out)
{
    static const char *const names[] = {"name", "arguments"};
    static const char *const files[] = {"statement", "proof"};
    JsonSlice field[2], text[2];
    object_members(params, names, 2, field);
    if (!token_text(&field[0], "verify") || (field[1].p && !token_is(&field[1], "{")))
        return MCP_PARAMS;
    if (object_members(&field[1], files, 2, text) != 2 || !token_is(&text[0], "\"") ||
        !token_is(&text[1], "\""))
        return MCP_ARGUMENTS;
    return check_strings(s, &text[0], &text[1], out);
}

/* There are two older versions. Each other string gets the later one. If a field is
   absent or has a wrong type, the older form is not selected. */
static McpKind select_older(McpServer *s, const JsonSlice *params, const char **version)
{
    static const char *const names[] = {"protocolVersion", "capabilities", "clientInfo"};
    JsonSlice field[3];
    object_members(params, names, 3, field);
    if (!token_is(&field[0], "\"") || !token_is(&field[1], "{") || !token_is(&field[2], "{"))
        return MCP_PARAMS;
    s->older = 1;
    *version = json_is(&field[0], "2025-06-18") ? "2025-06-18" : "2025-11-25";
    return MCP_INITIALIZE;
}

/* Each form has one method that the other form does not have. */
static McpKind call_method(const McpServer *s, const JsonSlice *method, const JsonSlice *params,
                           McpReply *out)
{
    static const char *const cursor_name[] = {"cursor"};
    JsonSlice cursor;
    if (json_is(method, "tools/call"))
        return call_tool(s, params, out);
    if (json_is(method, s->older ? "ping" : "server/discover"))
        return s->older ? MCP_PING : MCP_DISCOVER;
    if (!json_is(method, "tools/list"))
        return MCP_METHOD;
    object_members(params, cursor_name, 1, &cursor);
    return cursor.p ? MCP_PARAMS : MCP_LIST;
}

/* The order of the tests is that of docs/SESSION.md. A request with no id gets no reply.
   OUT is zero before the call. */
static void answer(McpServer *s, const JsonSlice *line, McpReply *out)
{
    JsonSlice m[RPC_COUNT];
    out->kind = read_request(line, m);
    if (out->kind || !m[RPC_ID].p)
        return;
    out->id = m[RPC_ID];
    if (json_is(&m[RPC_METHOD], "initialize")) {
        out->kind = select_older(s, &m[RPC_PARAMS], &out->version);
    } else {
        if (!s->older)
            out->kind = check_version(&m[RPC_PARAMS], &out->text);
        if (!out->kind)
            out->kind = call_method(s, &m[RPC_METHOD], &m[RPC_PARAMS], out);
    }
    out->older = s->older;
}

/* Write the bytes of the client with no change. json_string would change UTF-8. */
static void put_token(const JsonSlice *token)
{
    if (token->p)
        fwrite(token->p, 1, token->n, stdout);
    else
        fputs("null", stdout);
}

/* The older form has no resultType, ttlMs and cacheScope. The result of `ping` is empty. */
static void put_result(const McpReply *r)
{
    fputs(",\"result\":{", stdout);
    if (!r->older)
        fputs("\"resultType\":\"complete\",", stdout);
    if (!r->older && r->kind < MCP_ARGUMENTS)
        fputs("\"ttlMs\":0,\"cacheScope\":\"private\",", stdout);
    if (r->kind == MCP_INITIALIZE)
        printf("\"protocolVersion\":\"%s\",\"capabilities\":{\"tools\":{}},\"serverInfo\":%s",
               r->version, server_info);
    if (r->kind == MCP_DISCOVER)
        printf("\"supportedVersions\":[\"%s\"],\"capabilities\":{\"tools\":{}},"
               "\"_meta\":{\"io.modelcontextprotocol/serverInfo\":%s}", mcp_version, server_info);
    if (r->kind == MCP_LIST)
        printf("\"tools\":[%s]", verify_tool);
    if (r->kind >= MCP_ARGUMENTS) {
        fputs("\"content\":[{\"type\":\"text\",\"text\":", stdout);
        json_string(r->kind == MCP_VERDICT ? r->object : wrong_arguments);
        fputs("}]", stdout);
        if (r->kind == MCP_VERDICT)
            printf(",\"structuredContent\":%s", r->object);
        printf(",\"isError\":%s", r->kind == MCP_VERDICT && !r->code ? "false" : "true");
    }
    puts("}}");
}

static void put_reply(const McpReply *r)
{
    static const struct { int code; const char *message; } errors[] = { /* by kind */
        {0, NULL}, {-32700, "Parse error"}, {-32600, "Invalid Request"},
        {-32601, "Method not found"}, {-32602, "Invalid params"}, {-32603, "Internal error"},
        {-32022, "Unsupported protocol version"}
    };
    if (r->kind == MCP_NONE)
        return;
    fputs("{\"jsonrpc\":\"2.0\",\"id\":", stdout);
    put_token(&r->id);
    if (r->kind > MCP_VERSION) {
        put_result(r);
        return;
    }
    printf(",\"error\":{\"code\":%d,\"message\":\"%s\"", errors[r->kind].code,
           errors[r->kind].message);
    if (r->kind == MCP_VERSION) {
        printf(",\"data\":{\"supported\":[\"%s\"],\"requested\":", mcp_version);
        put_token(&r->text);
        putchar('}');
    }
    puts("}}");
}

/* SIGINT is blocked while the server waits. line_read opens it only inside of the wait. A
   line can come from the last block with no wait, so the mark is tested here too. */
static LineCode next_line(LineReader *in, volatile sig_atomic_t *stop)
{
    sigset_t old;
    LineCode code;
    reply_begin(&old);
    code = line_read(in, &old, stop);
    reply_end(&old);
    return *stop ? LINE_STOP : code;
}

/* An interrupt before the first byte gives no reply. A later one waits for the last byte. */
static int send_reply(const McpReply *r, volatile sig_atomic_t *stop)
{
    sigset_t old;
    reply_begin(&old);
    if (!*stop)
        put_reply(r);
    reply_end(&old);
    return written(0);
}

/* One reply at most for each line, and it goes out before the next line is read. The mark
   of an interrupt is never cleared. It ends the loop, and file_end gives 130. SIGINT then
   stays blocked until the process ends, as in air_verify_files. */
int air_verify_mcp(const char *record)
{
    static const McpKind faults[] = {MCP_NONE, MCP_REQUEST, MCP_MEMORY}; /* by LineCode */
    static LineReader in;
    Invocation inv = {0};
    McpServer s = {0};
    McpReply r;
    LineCode code;
    int status = 0;
    if (!file_begin(&inv))
        return 2;
    s.record = record;
    s.stop = inv.options.stop;
    in.cap = MCP_LINE_CAP;
    while (!status && (code = next_line(&in, inv.options.stop)) <= LINE_MEMORY) {
        memset(&r, 0, sizeof(r));
        r.kind = faults[code];
        if (!r.kind)
            answer(&s, &in.line, &r);
        status = send_reply(&r, inv.options.stop);
    }
    line_free(&in);
    reply_begin(NULL);
    return file_end(code == LINE_FAULT ? 2 : status);
}

enum {
    HTTP_HEAD_CAP = 8192,
    HTTP_BODY_CAP = 4 + SV_STATEMENT_CAP + SV_PROOF_CAP,
    HTTP_REQUEST_MS = 30000,
    HTTP_CLOSE_MS = 1000,   /* for the write of a reply, and again for the discard after it */
    HTTP_REPLY_BYTES = 640, /* fields of at most 200 bytes, and SV_REPLY_BYTES */
    HTTP_BACKLOG = 16,      /* the clients that can wait for an accept */
    HTTP_MORE = 1,          /* the head is not complete */
    HTTP_NO_REPLY = 2       /* the client is gone, or an interrupt came */
};

/* The bytes of the head, its Content-Length, and 1 if the client waits for `100 Continue`. */
typedef struct { size_t bytes, length; int expects; } HttpHead;

/* The fields that have a use. Each other field is ignored. */
typedef enum {
    HTTP_HOST, HTTP_ORIGIN, HTTP_LENGTH, HTTP_CODING, HTTP_TYPE, HTTP_EXPECT, HTTP_FIELDS
} HttpField;

/* A part of the head, with no zero byte after it. */
typedef struct { const unsigned char *p; size_t n; } HttpText;

/* The parts of a head that has good lines. */
typedef struct {
    HttpText method, target;
    const unsigned char *version; /* the 8 bytes HTTP/D.D */
    unsigned count[HTTP_FIELDS];  /* by HttpField */
    HttpText value[HTTP_FIELDS];  /* by HttpField, the last one of each name, but 100-continue stays */
} HttpLines;

/* The count of bytes up to and with the first CR LF CR LF that starts at FROM or later, or 0. */
static size_t http_head_end(const unsigned char *p, size_t n, size_t from)
{
    size_t i;
    for (i = from; i + 4 <= n; ++i)
        if (!memcmp(p + i, "\r\n\r\n", 4))
            return i + 4;
    return 0;
}

/* FOLDED 1 ignores the case. */
static int http_same(const HttpText *t, const char *want, int folded)
{
    return t->n == strlen(want) &&
           !(folded ? strncasecmp((const char *)t->p, want, t->n) : memcmp(t->p, want, t->n));
}

static int http_digit(unsigned char c)
{
    return c >= '0' && c <= '9';
}

static int http_blank(unsigned char c)
{
    return c == ' ' || c == '\t';
}

/* The count of token bytes at the start of a text (RFC 9110, section 5.6.2). */
static size_t http_token(const HttpText *t)
{
    size_t n = 0;
    while (n < t->n && (http_digit(t->p[n]) || ((t->p[n] | 32) >= 'a' && (t->p[n] | 32) <= 'z') ||
                        (t->p[n] && strchr("!#$%&'*+-.^_`|~", t->p[n]))))
        ++n;
    return n;
}

/* Take one line and its CR LF. The only control byte in a good line is a tab. */
static int http_line(SvCursor *head, HttpText *line)
{
    size_t n = 0;
    while (n < head->left && (head->p[n] == '\t' || (head->p[n] >= 32 && head->p[n] != 127)))
        ++n;
    line->n = n;
    line->p = take(head, n + 2);
    return line->p && !memcmp(line->p + n, "\r\n", 2);
}

/* METHOD, TARGET and HTTP/D.D with one space between them. */
static int http_request_line(const HttpText *line, HttpLines *out)
{
    const size_t method = http_token(line);
    size_t end = method + 1;
    if (!method || method == line->n || line->p[method] != ' ')
        return 0;
    while (end < line->n && line->p[end] > 32 && line->p[end] < 127)
        ++end;
    out->method.p = line->p;
    out->method.n = method;
    out->target.p = line->p + method + 1;
    out->target.n = end - method - 1;
    out->version = line->p + end + 1;
    return out->target.n && line->n - end == 9 && line->p[end] == ' ' &&
           !memcmp(out->version, "HTTP/", 5) && http_digit(out->version[5]) &&
           out->version[6] == '.' && http_digit(out->version[7]);
}

/* A token, a colon at once, and the value with no blanks around it. So a folded line, a blank
   before the colon, an empty name and a line with no colon are bad. An Expect of 100-continue stays
   when a different expectation comes after it, because each other expectation is ignored. */
static int http_field_line(const HttpText *line, HttpLines *out)
{
    static const char *const names[] = { /* by HttpField */
        "Host", "Origin", "Content-Length", "Transfer-Encoding", "Content-Type", "Expect"
    };
    HttpText name = {line->p, http_token(line)}, value;
    unsigned i;
    if (!name.n || name.n == line->n || line->p[name.n] != ':')
        return 0;
    value.p = line->p + name.n + 1;
    value.n = line->n - name.n - 1;
    for (; value.n && http_blank(*value.p); --value.n)
        ++value.p;
    while (value.n && http_blank(value.p[value.n - 1]))
        --value.n;
    for (i = 0; i < HTTP_FIELDS; ++i)
        if (http_same(&name, names[i], 1)) {
            ++out->count[i];
            if (i != HTTP_EXPECT || !http_same(out->value + i, "100-continue", 1))
                out->value[i] = value;
        }
    return 1;
}

/* All lines of a complete head, or 0 for bad syntax. One CR LF before the request line is ignored. */
static int http_lines(SvCursor *head, HttpLines *out)
{
    HttpText line;
    int ok;
    if (!memcmp(head->p, "\r\n", 2))
        take(head, 2);
    ok = http_line(head, &line) && http_request_line(&line, out);
    while (ok && (ok = http_line(head, &line)) && line.n)
        ok = http_field_line(&line, out);
    return ok;
}

/* One or more digits. Over the cap the number does not change again, so it cannot wrap. */
static int http_number(const HttpText *t, size_t *out)
{
    size_t i, n = 0;
    for (i = 0; i < t->n && http_digit(t->p[i]); ++i)
        n = n > HTTP_BODY_CAP ? n : 10*n + (size_t)(t->p[i] - '0');
    *out = n;
    return t->n && i == t->n;
}

/* The two names of this server. PORT is the bound port. */
static int http_here(const HttpText *authority, unsigned port)
{
    char address[32], name[32];
    snprintf(address, sizeof(address), "127.0.0.1:%u", port);
    snprintf(name, sizeof(name), "localhost:%u", port);
    return http_same(authority, address, 1) || http_same(authority, name, 1);
}

/* Divide the target http://AUTHORITY/PATH. Each other target is only a path, and AUTHORITY stays
   as it is. */
static void http_target(const HttpText *target, HttpText *authority, HttpText *path)
{
    const size_t start = strlen("http://");
    size_t end = start;
    *path = *target;
    if (target->n < start || strncasecmp((const char *)target->p, "http://", start))
        return;
    while (end < target->n && !strchr("/?#", target->p[end]))
        ++end;
    authority->p = target->p + start;
    authority->n = end - start;
    path->p = target->p + end;
    path->n = target->n - end;
}

/* The tests of a head with good lines, in the order of docs/SESSION.md: 0 or a status. */
static int http_judge(const HttpLines *h, unsigned port, size_t *length)
{
    const unsigned *count = h->count;
    const HttpText *value = h->value;
    HttpText authority = {NULL, 0}, path;
    http_target(&h->target, &authority, &path);
    if (count[HTTP_HOST] != 1 || count[HTTP_LENGTH] > 1 ||
        (count[HTTP_LENGTH] && (count[HTTP_CODING] || !http_number(value + HTTP_LENGTH, length))))
        return 400;
    if (h->version[5] != '1')
        return 505;
    if (count[HTTP_ORIGIN] || !http_here(value + HTTP_HOST, port) ||
        (authority.p && !http_here(&authority, port)))
        return 403;
    if (!http_same(&path, "/v1/verify", 0))
        return 404;
    if (!http_same(&h->method, "POST", 0))
        return 405;
    if (!count[HTTP_LENGTH])
        return 411;
    if (*length > HTTP_BODY_CAP)
        return 413;
    return count[HTTP_TYPE] == 1 && http_same(value + HTTP_TYPE, "application/octet-stream", 1) ? 0 : 415;
}

/* Read the head at the start of P, which can have bytes of the body after it. The result is 0 with
   OUT, HTTP_MORE, or the status of the first test that refuses. PORT is the bound port. */
static int http_head(const unsigned char *p, size_t n, unsigned port, HttpHead *out)
{
    const size_t bytes = http_head_end(p, n, 0);
    SvCursor head = {p, bytes};
    HttpLines h = {0};
    size_t length = 0;
    int status;
    if (!bytes || bytes > HTTP_HEAD_CAP)
        return bytes || n > HTTP_HEAD_CAP ? 431 : HTTP_MORE;
    status = http_lines(&head, &h) ? http_judge(&h, port, &length) : 400;
    if (status)
        return status;
    out->bytes = bytes;
    out->length = length;
    out->expects = h.version[7] != '0' && http_same(h.value + HTTP_EXPECT, "100-continue", 1);
    return 0;
}

/* The server of one port. STOP is 1 after an interrupt. OPEN is the signal mask with SIGINT open. */
typedef struct { const char *record; volatile sig_atomic_t *stop; sigset_t open; unsigned port; } HttpServer;

/* END is the time of the monotonic clock MS after now. */
static void http_after(struct timespec *end, long ms)
{
    memset(end, 0, sizeof(*end));
    clock_gettime(CLOCK_MONOTONIC, end);
    end->tv_sec += ms/1000;
    end->tv_nsec += ms%1000*1000000;
    if (end->tv_nsec >= 1000000000) {
        end->tv_nsec -= 1000000000;
        ++end->tv_sec;
    }
}

/* Wait for input and read one time, up to CAP bytes in IN. As for each reader here, the result is 0
   to go on, or a final value: a status or HTTP_NO_REPLY. */
static int http_input(const HttpServer *s, int fd, const struct timespec *end, SvBytes *in, size_t cap)
{
    const WaitCode code = descriptor_wait(fd, 0, end, &s->open, s->stop);
    ssize_t n;
    if (code != WAIT_READY)
        return code == WAIT_TIME ? 408 : HTTP_NO_REPLY;
    n = read(fd, in->p + in->n, cap - in->n);
    if (n > 0)
        in->n += (size_t)n;
    return n > 0 || (n < 0 && (errno == EINTR || errno == EAGAIN)) ? 0 : HTTP_NO_REPLY;
}

/* IN has room for one byte more than the cap. The end can start in the last 3 bytes of the reads before. */
static int http_read_head(const HttpServer *s, int fd, const struct timespec *end, SvBytes *in, HttpHead *head)
{
    size_t old, bytes = 0;
    int status = 0;
    while (!status && !bytes && in->n <= HTTP_HEAD_CAP) {
        old = in->n;
        status = http_input(s, fd, end, in, HTTP_HEAD_CAP + 1);
        bytes = http_head_end(in->p, in->n, old < 3 ? 0 : old - 3);
    }
    return status ? status : http_head(in->p, in->n, s->port, head);
}

/* 1 if all bytes went out in the time. The wait keeps SIGINT blocked, so an interrupt does not cut
   the text. After an interrupt in the check the mark is there, and no byte goes out. */
static int http_write(const HttpServer *s, int fd, const char *p, size_t n)
{
    struct timespec end;
    sigset_t held;
    ssize_t k;
    http_after(&end, HTTP_CLOSE_MS);
    sigprocmask(SIG_BLOCK, NULL, &held);
    sigaddset(&held, SIGINT);
    while (n && descriptor_wait(fd, 1, &end, &held, s->stop) == WAIT_READY) {
        k = write(fd, p, n);
        if (k < 0 && errno != EINTR && errno != EAGAIN)
            return 0;
        p += k > 0 ? k : 0;
        n -= k > 0 ? (size_t)k : 0;
    }
    return !n;
}

/* IN can have the start of the body after the head. A client that waits for `100 Continue` gets it
   only if no byte of the body came with the head. Bytes after the body are ignored. The caller frees
   BODY for each result. */
static int http_read_body(const HttpServer *s, int fd, const struct timespec *end, const SvBytes *in,
                          const HttpHead *head, SvBytes *body)
{
    static const char go_on[] = "HTTP/1.1 100 Continue\r\n\r\n";
    const size_t there = in->n - head->bytes;
    int status = 0;
    body->p = malloc(head->length ? head->length : 1);
    if (!body->p)
        return 500;
    body->n = there < head->length ? there : head->length;
    memcpy(body->p, in->p + head->bytes, body->n);
    if (head->expects && head->length && !there && !http_write(s, fd, go_on, sizeof(go_on) - 1))
        status = HTTP_NO_REPLY;
    while (!status && body->n < head->length)
        status = http_input(s, fd, end, body, head->length);
    return status;
}

/* The status of a verdict. */
static int http_status(SvCode code)
{
    return code == SV_OK ? 200 : code == SV_REPLAY ? 409 : code == SV_RECORD ? 500 : 422;
}

/* The body is the statement length, the statement and the proof file. The status comes from the code
   only. After a memory fault it is 500, and LINE is empty. SIGINT is open in the check, because
   store_record does not count an interrupt that the caller blocks. */
static int http_check(const HttpServer *s, const SvBytes *body, char line[SV_REPLY_BYTES])
{
    SvCursor rest = {body->p, body->n};
    SvBytes statement, proof;
    SvCode code = SV_LENGTH;
    sigset_t held;
    uint32_t length;
    int known = 1;
    sigprocmask(SIG_SETMASK, &s->open, &held);
    if (take_word(&rest, &length) || length > rest.left) {
        reply_text(code, AIR_OK, NULL, s->record, line);
    } else {
        statement.p = body->p + 4;
        statement.n = length;
        proof.p = statement.p + length;
        proof.n = rest.left - length;
        known = check_verdict(s->record, s->stop, &statement, &proof, &code, line);
    }
    sigprocmask(SIG_SETMASK, &held, NULL);
    if (!known)
        line[0] = 0;
    return known ? http_status(code) : 500;
}

/* The bytes of a reply and their count. LINE has no LF. If it is empty, so is the body. */
static size_t http_reply(int status, const char *line, char out[HTTP_REPLY_BYTES])
{
    static const struct { int status; const char *phrase; } known[] = { /* 500 is the last one */
        {200, "OK"}, {400, "Bad Request"}, {403, "Forbidden"}, {404, "Not Found"},
        {405, "Method Not Allowed"}, {408, "Request Timeout"}, {409, "Conflict"},
        {411, "Length Required"}, {413, "Content Too Large"}, {415, "Unsupported Media Type"},
        {422, "Unprocessable Content"}, {431, "Request Header Fields Too Large"},
        {505, "HTTP Version Not Supported"}, {500, "Internal Server Error"}
    };
    static const char *const days[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char *const months[] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    const time_t now = time(NULL);
    struct tm t = {0};
    size_t i = 0;
    while (i + 1 < sizeof(known)/sizeof(*known) && known[i].status != status)
        ++i;
    gmtime_r(&now, &t);
    return (size_t)snprintf(out, HTTP_REPLY_BYTES,
                            "HTTP/1.1 %d %s\r\n"
                            "Date: %s, %02d %s %04d %02d:%02d:%02d GMT\r\n"
                            "Connection: close\r\n%sContent-Length: %zu\r\n%s\r\n%s%s",
                            known[i].status, known[i].phrase, days[t.tm_wday], t.tm_mday, months[t.tm_mon],
                            t.tm_year + 1900, t.tm_hour, t.tm_min, t.tm_sec,
                            *line ? "Content-Type: application/json\r\n" : "", *line ? strlen(line) + 1 : 0,
                            status == 405 ? "Allow: POST\r\n" : "", line, *line ? "\n" : "");
}

/* A close with input that nobody read can destroy the reply. So end the output, and read until the
   client closes or the time is over. IN is only room for the bytes. */
static void http_discard(const HttpServer *s, int fd, SvBytes *in)
{
    struct timespec end;
    http_after(&end, HTTP_CLOSE_MS);
    shutdown(fd, SHUT_WR);
    do {
        in->n = 0;
    } while (!http_input(s, fd, &end, in, HTTP_HEAD_CAP + 1));
}

/* One request and its reply. The caller closes FD. The time of the request starts here. If the client
   is gone, fcntl can fail, and the first read shows it. */
static void http_connection(const HttpServer *s, int fd)
{
    unsigned char bytes[HTTP_HEAD_CAP + 1];
    char line[SV_REPLY_BYTES] = "", out[HTTP_REPLY_BYTES];
    SvBytes in = {bytes, 0}, body = {NULL, 0};
    HttpHead head;
    struct timespec end;
    int status;
    http_after(&end, HTTP_REQUEST_MS);
    fcntl(fd, F_SETFL, O_NONBLOCK);
    status = http_read_head(s, fd, &end, &in, &head);
    if (!status)
        status = http_read_body(s, fd, &end, &in, &head, &body);
    if (!status)
        status = http_check(s, &body, line);
    free(body.p);
    if (status != HTTP_NO_REPLY && http_write(s, fd, out, http_reply(status, line, out)))
        http_discard(s, fd, &in);
}

/* 1 if the next connection gets a descriptor that descriptor_wait takes. A new descriptor has the
   lowest free number, so the number of LISTENER is lower and is good too. */
static int http_room(int listener)
{
    const int next = dup(listener);
    if (next >= 0)
        close(next);
    return next >= 0 && next < FD_SETSIZE;
}

/* The descriptor of a socket that listens on 127.0.0.1, and its port in BOUND. With PORT 0 the system
   selects a free port. After a fault, or with no room for a connection, the result is -1, and nothing
   is open. */
static int http_listen(unsigned port, unsigned *bound)
{
    const int fd = socket(AF_INET, SOCK_STREAM, 0), on = 1;
    struct sockaddr_in at = {0};
    socklen_t size = sizeof(at);
    if (fd < 0)
        return -1;
    at.sin_family = AF_INET;
    at.sin_port = htons((uint16_t)port);
    at.sin_addr.s_addr = htonl(0x7f000001);
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) ||
        bind(fd, (const struct sockaddr *)&at, sizeof(at)) || listen(fd, HTTP_BACKLOG) ||
        getsockname(fd, (struct sockaddr *)&at, &size) || fcntl(fd, F_SETFL, O_NONBLOCK) || !http_room(fd)) {
        close(fd);
        return -1;
    }
    *bound = ntohs(at.sin_port);
    return fd;
}

/* Serve the next connection: 0 to go on, or 2 after an interrupt or a fault that can come again. A
   fault of one connection does not end the server. */
static int http_next(const HttpServer *s, int listener)
{
    int fd;
    if (descriptor_wait(listener, 0, NULL, &s->open, s->stop) != WAIT_READY)
        return 2;
    fd = accept(listener, NULL, NULL);
    if (fd < 0)
        return errno == EAGAIN || errno == EINTR || errno == ECONNABORTED ? 0 : 2;
    http_connection(s, fd);
    close(fd);
    return 0;
}

/* SIGPIPE is ignored, so a client that goes away does not end the process. The mark of an interrupt
   ends the loop, and file_end gives 130. SIGINT then stays blocked until the process ends, as in
   air_verify_mcp. */
int air_verify_serve(const char *record, unsigned port)
{
    struct sigaction ignore = {0};
    Invocation inv = {0};
    HttpServer s = {0};
    int listener, status;
    ignore.sa_handler = SIG_IGN;
    sigemptyset(&ignore.sa_mask);
    if (!file_begin(&inv) || sigaction(SIGPIPE, &ignore, NULL))
        return 2;
    s.record = record;
    s.stop = inv.options.stop;
    listener = http_listen(port, &s.port);
    if (listener < 0) {
        fprintf(stderr, "langc: IO: 0:0: cannot listen on 127.0.0.1:%u; use a free port or 0\n", port);
        return file_end(2);
    }
    reply_begin(&s.open);
    printf("http://127.0.0.1:%u/v1/verify\n", s.port);
    status = written(0);
    while (!status)
        status = http_next(&s, listener);
    close(listener);
    return file_end(status);
}

/* The inventory must have one place for each cache slot of the relation. */
typedef char SessionSlots[(int)CACHE_LIST == (int)AIR_CACHE_SLOTS ? 1 : -1];

/* The link entry of one action. RUN, SESSION and SLOT are those of the maker.
   BLIND is a secret, so clear each copy. */
typedef struct {
    ZkDigest key, binding, run, session;
    uint32_t slot;
    ZkDigest blind;
} LinkEntry;

struct SessionWork {
    ZkDigest run;    /* the run identifier */
    int listed;      /* 1 if the inventory is complete */
    CacheList cache; /* the eligible entries before the run */
    unsigned linked; /* bit i is set if link[i] is the entry of the hit in slot i */
    LinkEntry link[BUILD_SLOTS];
};

/* The reasons in the order of the table in docs/SESSION.md. */
typedef enum {
    NP_FAILED, NP_INTERRUPTED, NP_SOURCES, NP_ENTRIES, NP_ROWS, NP_CANDIDATE,
    NP_LINK, NP_PROVER, NP_STOPPED, NP_STORE,
    NP_NONE /* there is a proof, so it has no name */
} NoProof;

static const char *reason_text(NoProof reason)
{
    static const char *const names[] = {
        "RunFailed", "RunInterrupted", "SourceLimit", "EntryLimit", "RowLimit",
        "CandidateAbsent", "LinkMissing", "ProverFault", "ProofInterrupted", "StoreFault"
    };
    return names[reason];
}

static const char random_source[] = "/dev/urandom";

static void wipe(void *data, size_t n)
{
    volatile unsigned char *p = data;
    size_t i;
    for (i = 0; i < n; ++i)
        p[i] = 0;
}

/* All bytes come from the source, or the result is 0. No copy stays. */
static int random_from(const char *source, void *out, size_t n)
{
    SvBytes b = {NULL, 0};
    int ok, fd = open(source, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return 0;
    ok = read_up_to(fd, n, &b) && b.n == n;
    if (ok)
        memcpy(out, b.p, n);
    if (b.p)
        wipe(b.p, b.n);
    free(b.p);
    close(fd);
    return ok;
}

/* The identifier has all 32 bytes from the system source, or there is none. */
static int random_run(ZkDigest *run)
{
    return random_from(random_source, run->bytes, sizeof(run->bytes));
}

/* The identifier comes first, so its fault changes nothing in the tree. */
SessionWork *session_begin(BuildTree *tree, const RunOptions *o, FsCode *recovery)
{
    SessionWork *w = calloc(1, sizeof(*w));
    FsCode inventory = FS_OK;
    if (w && !random_run(&w->run)) {
        fputs("langc: IO: cannot read the system random source\n", stderr);
        free(w);
        return NULL;
    }
    /* The runner reports a stop or a recovery fault in the build reply.
       Only a failed inventory read is a host error here. */
    *recovery = w && !*o->stop ? cache_recover(tree) : FS_OK;
    if (w && *recovery == FS_OK && !*o->stop) {
        inventory = cache_list(tree, o->stop, &w->cache);
        w->listed = inventory == FS_OK && !*o->stop;
    }
    if (!w || inventory != FS_OK) {
        puts("{\"schema\":\"kiln-host-v1\",\"error\":\"Io\"}");
        free(w);
        return NULL;
    }
    return w;
}

/* air_index can stop at another fault before it counts the sources. */
static int sources_over(const BuildGraph *g)
{
    const Location *seen[AIR_SOURCES_MAX];
    unsigned i, j, k, n = 0;
    for (i = 0; i < g->count; ++i) {
        const BuildCmd *c = &g->rule[i].cmd;
        if (g->key[i] != i)
            continue;
        for (j = 0; j < c->argc; ++j) {
            const BuildArg *a = &c->args[j];
            if (!build_read(a->kind) || !a->loc.source)
                continue;
            for (k = 0; k < n; ++k)
                if (same_location(seen[k], &a->loc))
                    break;
            if (k < n)
                continue;
            if (n == AIR_SOURCES_MAX)
                return 1;
            seen[n++] = &a->loc;
        }
    }
    return 0;
}

typedef struct {
    AirStatement statement;
    AirTags tags;
    AirCircuit circuit;
} RowCount;

/* The layout of the prover gives the count, with the rows of the tags. Only the
   graph decides it, so each action can have the decision AIR_RUN. A hash message
   that is too long has the same code as too many rows, but a row is free then. */
static AirError session_rows(const BuildGraph *g, int *over)
{
    RowCount *r = calloc(1, sizeof(*r));
    AirError e;
    unsigned i;
    if (!r)
        return AIR_MEMORY;
    r->statement.graph = *g;
    for (i = 0; i < g->count; ++i)
        if (g->key[i] == i)
            r->statement.options.step[i].decision = AIR_RUN;
    r->tags.count = representatives(g);
    e = air_compile_session(&r->statement, &r->tags, &r->circuit);
    *over = e == AIR_LIMIT && r->circuit.shape.used == AIR_ROWS_MAX;
    free(r);
    return e;
}

static int candidate_absent(const BuildGraph *g, const LiveRun *run)
{
    unsigned i;
    for (i = 0; i < g->count; ++i)
        if (g->key[i] == i && (run->step[i].row.candidates & ~run->step[i].row.available))
            return 1;
    return 0;
}

/* load_links comes first. */
static int link_missing(const SessionWork *w, const BuildGraph *g, const LiveRun *run)
{
    unsigned i;
    for (i = 0; i < g->count; ++i)
        if (g->key[i] == i && ((run->hits & ~w->linked) >> i & 1))
            return 1;
    return 0;
}

/* A file has one digest in a run. Two different ones are a fault. */
static AirError put_digest(AirFile *file, const Digest *text)
{
    ZkDigest d;
    if (!air_from_hex(text, &d))
        return AIR_FILE;
    if (file->n && memcmp(file->bytes, d.bytes, sizeof(d.bytes)))
        return AIR_WITNESS;
    file->n = sizeof(d.bytes);
    memcpy(file->bytes, d.bytes, sizeof(d.bytes));
    return AIR_OK;
}

static AirError witness_row(const BuildGraph *g, const AirFiles *index,
                            const ActionRecord *row, unsigned i, AirWitness *w)
{
    AirError e = AIR_OK;
    unsigned j;
    if (row->inputs > BUILD_ARGS || row->count != g->rule[i].count)
        return AIR_WITNESS;
    for (j = 0; !e && j < row->inputs; ++j) {
        const Artifact *read = &row->reads[j];
        int k;
        if (!read->loc.source || !(row->available >> j & 1))
            continue;
        k = air_locate(g, index, &read->loc);
        e = k < 0 ? AIR_PLAN : put_digest(&w->file[k], &read->digest);
    }
    for (j = 0; !e && j < row->count; ++j)
        e = put_digest(&w->file[index->output[i]+j], &row->outputs[j].digest);
    return e;
}

/* The files have the mode AIR_DIGEST. A file without a digest is a fault. */
static AirError witness_files(const LiveRun *run, AirWitness *w)
{
    const BuildGraph *g = &w->graph;
    AirFiles *index = calloc(1, sizeof(*index));
    AirError e;
    unsigned i;
    if (!index)
        return AIR_MEMORY;
    e = air_index(&w->graph, index);
    for (i = 0; !e && i < g->count; ++i) {
        const ActionRecord *row = live_outputs(g, run, i);
        if (g->key[i] == i)
            e = row ? witness_row(g, index, row, i, w) : AIR_WITNESS;
    }
    for (i = 0; !e && i < index->files; ++i)
        if (w->file[i].n != sizeof(ZkDigest))
            e = AIR_FILE;
    free(index);
    return e;
}

/* All entries go in, in the order of the list. */
static AirError witness_cache(const CacheList *cache, AirWitness *w)
{
    unsigned i, j;
    for (i = 0; i < cache->count; ++i) {
        const CacheEntry *from = &cache->entry[i];
        ZkDigest key, files[BUILD_OUTPUTS];
        if (from->count > BUILD_OUTPUTS || !air_from_hex(&from->key, &key) ||
            !air_from_hex(&from->snapshot, &w->cache[i].snapshot))
            return AIR_WITNESS;
        for (j = 0; j < from->count; ++j)
            if (!air_from_hex(&from->output[j], &files[j]))
                return AIR_WITNESS;
        air_binding(&key, files, from->count, &w->cache[i].binding);
        w->cache[i].valid = 1;
    }
    return AIR_OK;
}

/* A hit stays a hit, also with the option repeat. */
static AirError witness_choices(const BuildGraph *g, const LiveRun *run,
                                const RunOptions *o, AirOptions *choices)
{
    unsigned i;
    choices->mode = AIR_DIGEST;
    choices->force = o->force != 0;
    choices->repeat = o->repeat != 0;
    for (i = 0; i < g->count; ++i) {
        if (g->key[i] != i)
            continue;
        if (!((run->hits ^ run->executed) >> i & 1))
            return AIR_OUTCOME;
        choices->step[i].found = run->step[i].row.found;
        choices->step[i].decision = run->hits >> i & 1 ? AIR_HIT :
                                    o->repeat ? AIR_REPEAT : AIR_RUN;
    }
    return AIR_OK;
}

/* Fill the private input of the relation from a finished run. The blinders stay
   zero. A list with too many entries is refused before the first write. */
static AirError session_witness(const BuildGraph *g, const LiveRun *run,
                                const CacheList *cache, const RunOptions *o,
                                AirOptions *choices, AirWitness *w)
{
    AirError e;
    if (cache->count > AIR_CACHE_SLOTS)
        return AIR_LIMIT;
    memset(w, 0, sizeof(*w));
    memset(choices, 0, sizeof(*choices));
    w->graph = *g;
    memcpy(w->visits, run->visits, sizeof(w->visits));
    e = witness_files(run, w);
    if (!e)
        e = witness_cache(cache, w);
    if (!e)
        e = witness_choices(&w->graph, run, o, choices);
    return e;
}

/* A hit needs its own entry, with the same snapshot and the same outputs. */
static int hit_entry(const AirWitness *w, const AirReceipt *r, unsigned i)
{
    unsigned j;
    for (j = 0; j < AIR_CACHE_SLOTS; ++j)
        if (w->cache[j].valid &&
            !memcmp(&w->cache[j].snapshot, &r->snapshot[i], sizeof(ZkDigest)) &&
            !memcmp(&w->cache[j].binding, &r->binding[i], sizeof(ZkDigest)))
            return 1;
    return 0;
}

static int row_agrees(const ActionRecord *row, const AirReceipt *r, unsigned i)
{
    Digest key, snapshot;
    air_hex(r->key[i], &key);
    air_hex(r->snapshot[i], &snapshot);
    return !strcmp(key.hex, row->key.hex) && !strcmp(snapshot.hex, row->snapshot.hex);
}

/* Commit to the witness. The keys and the snapshots must be those of the run.
   After a fault the caller must not use the statement. */
static AirError session_commit(const BuildGraph *g, const LiveRun *run,
                               const AirOptions *choices, const AirWitness *w,
                               AirStatement *s, AirReceipt *r)
{
    AirError e = air_commit(w, choices, s, r);
    unsigned i;
    for (i = 0; !e && i < g->count; ++i) {
        if (g->key[i] != i)
            continue;
        if (!row_agrees(&run->step[i].row, r, i) ||
            (choices->step[i].decision == AIR_HIT && !hit_entry(w, r, i)))
            e = AIR_WITNESS;
    }
    return e;
}

/* The entries of the actions that ran, in slot order. */
typedef struct {
    unsigned count;
    LinkEntry entry[BUILD_SLOTS];
} LinkEntries;

/* The statement file and the proof of one run, in memory. The only secrets here
   are the blinders in LINKS, and drop_proof clears them. */
typedef struct {
    SvBytes statement;
    AirProof proof;
    AirInitial root;
    AirSessionDigest digest;
    LinkEntries links;
    volatile sig_atomic_t *stop;
    int stopped; /* the proof ended only because of an interrupt */
} SessionProof;

/* All that the prover needs. It has the secrets, so clear it before free. */
typedef struct {
    AirOptions choices;
    AirWitness witness;
    AirStatement statement;
    AirReceipt receipt;
    AirBlinders links;
    LinkEntry from[BUILD_SLOTS]; /* the entry of the hit in each slot */
    AirTags tags;
    AirWork work;
} SessionDraft;

/* Fresh secrets for one proof: the four blinders of S9 and one for each tag. */
static AirError draw_secrets(const char *source, SessionDraft *d)
{
    d->links.count = representatives(&d->witness.graph);
    return random_from(source, d->witness.blind, sizeof(d->witness.blind)) &&
           random_from(source, d->links.blind, d->links.count*sizeof(d->links.blind[0])) ?
           AIR_OK : AIR_ENTROPY;
}

/* The blinder of a hit is that of its entry, so its tag is that of the maker. The
   fresh one of draw_secrets is not used then. */
static void use_links(const SessionWork *w, SessionDraft *d)
{
    const BuildGraph *g = &d->witness.graph;
    unsigned i, k = 0;
    for (i = 0; i < g->count; ++i) {
        if (g->key[i] != i)
            continue;
        if (d->choices.step[i].decision == AIR_HIT) {
            d->from[i] = w->link[i];
            d->links.blind[k] = w->link[i].blind;
        }
        ++k;
    }
}

/* Tag k belongs to representative k in slot order, not to slot k. */
static void session_tags(const BuildGraph *g, const AirReceipt *r, const AirBlinders *links,
                         AirTags *tags)
{
    unsigned i, k = 0;
    for (i = 0; i < g->count; ++i)
        if (g->key[i] == i) {
            air_link_tag(&links->blind[k], &r->binding[i], &tags->tag[k]);
            ++k;
        }
    tags->count = k;
}

enum { LINK_ENTRY_BYTES = 204, LINK_PATH = 96 };

/* PATH has LINK_PATH bytes. The hex digits of the name are lower case. */
static void link_file(const ZkDigest *key, char *path)
{
    Digest name;
    air_hex(*key, &name);
    snprintf(path, LINK_PATH, "links/%s", name.hex);
}

/* OUT gets all LINK_ENTRY_BYTES, with the secret. */
static void link_entry_bytes(const LinkEntry *l, unsigned char *out)
{
    unsigned char *p = add_bytes(out, "KILNLNK1", 8);
    ZkDigest h;
    p = add_bytes(p, l->key.bytes, 32);
    p = add_bytes(p, l->binding.bytes, 32);
    p = add_bytes(p, l->run.bytes, 32);
    p = add_bytes(p, l->session.bytes, 32);
    p = add_word(p, l->slot);
    p = add_bytes(p, l->blind.bytes, 32);
    h = zk_raw_hash(out, (ZkLength){LINK_ENTRY_BYTES - 32});
    add_bytes(p, h.bytes, 32);
}

/* FILE has all LINK_ENTRY_BYTES. After a refusal OUT can have the secret. */
static int take_link_entry(const unsigned char *file, LinkEntry *out)
{
    SvCursor c = {file + 8, LINK_ENTRY_BYTES - 8};
    ZkDigest h = zk_raw_hash(file, (ZkLength){LINK_ENTRY_BYTES - 32});
    return !memcmp(file, "KILNLNK1", 8) && !memcmp(file + LINK_ENTRY_BYTES - 32, h.bytes, 32) &&
           !take_digest(&c, &out->key) && !take_digest(&c, &out->binding) &&
           !take_digest(&c, &out->run) && !take_digest(&c, &out->session) &&
           !take_word(&c, &out->slot) && out->slot < BUILD_SLOTS && !take_digest(&c, &out->blind);
}

/* Read the entry with the name KEY. It must have KEY and BINDING. Each other
   entry counts as missing: the result is 0, and OUT has only zero bytes. */
static int read_link_entry(int state, const ZkDigest *key, const ZkDigest *binding, LinkEntry *out)
{
    unsigned char file[LINK_ENTRY_BYTES];
    unsigned used;
    Digest name;
    int dir, ok = 0;
    air_hex(*key, &name);
    if (fs_directory(state, "links", 0, &dir) == FS_OK) {
        ok = fs_read(dir, name.hex, file, sizeof(file), &used) == FS_OK &&
             used == sizeof(file) && find_name(dir, name.hex) == SV_OK &&
             take_link_entry(file, out) && !memcmp(out->key.bytes, key->bytes, 32) &&
             !memcmp(out->binding.bytes, binding->bytes, 32);
        close(dir);
    }
    wipe(file, sizeof(file));
    if (!ok)
        wipe(out, sizeof(*out));
    return ok;
}

/* The key and the output binding B of an action that is done. */
static int row_binding(const ActionRecord *row, ZkDigest *key, ZkDigest *binding)
{
    ZkDigest files[BUILD_OUTPUTS];
    unsigned j;
    if (!row || row->count > BUILD_OUTPUTS || !air_from_hex(&row->key, key))
        return 0;
    for (j = 0; j < row->count; ++j)
        if (!air_from_hex(&row->outputs[j].digest, &files[j]))
            return 0;
    air_binding(key, files, row->count, binding);
    return 1;
}

/* Read the entry of each hit. An entry with another B than the hit is missing. */
static void load_links(int state, const BuildGraph *g, const LiveRun *run, SessionWork *w)
{
    unsigned i;
    for (i = 0; i < g->count; ++i) {
        ZkDigest key, binding;
        if (g->key[i] == i && (run->hits >> i & 1) &&
            row_binding(live_outputs(g, run, i), &key, &binding) &&
            read_link_entry(state, &key, &binding, &w->link[i]))
            w->linked |= 1u << i;
    }
}

/* The number of links, then one link for each hit in slot order. The slot in the
   maker comes from the entry. */
static unsigned char *add_links(unsigned char *p, const SessionDraft *d)
{
    const BuildGraph *g = &d->witness.graph;
    unsigned char *count = p;
    unsigned i, n = 0;
    p += 4;
    for (i = 0; i < g->count; ++i) {
        if (g->key[i] != i || d->choices.step[i].decision != AIR_HIT)
            continue;
        p = add_word(p, i);
        p = add_bytes(p, d->from[i].run.bytes, 32);
        p = add_bytes(p, d->from[i].session.bytes, 32);
        p = add_word(p, d->from[i].slot);
        ++n;
    }
    add_word(count, n);
    return p;
}

/* The whole file. The main root, the last 32 bytes, stays zero. */
static AirError statement_bytes(const ZkDigest *run, const SessionDraft *d, SvBytes *out)
{
    unsigned char *p = calloc(1, SV_STATEMENT_CAP);
    size_t n = 0;
    AirError e;
    out->p = p;
    if (!p)
        return AIR_MEMORY;
    p = add_word(add_bytes(p, "KILNSES1", 8), 1);
    p = add_bytes(p, run->bytes, sizeof(run->bytes));
    e = air_encode(&d->statement, p + 4, AIR_PUBLIC_CAP, &n);
    if (e)
        return e;
    p = add_word(p, (uint32_t)n) + n;
    p = add_word(p, d->tags.count);
    p = add_bytes(p, d->tags.tag, d->tags.count*sizeof(d->tags.tag[0]));
    p = add_links(p, d) + 32;
    out->n = (size_t)(p - out->p);
    return AIR_OK;
}

static int stop_asked(SessionProof *made)
{
    made->stopped = *made->stop != 0;
    return made->stopped;
}

/* The prover calls this one time with its main root. The file is complete then.
   The digest comes from the reader of `verify`, so a file that `verify` refuses
   ends the proof here. */
static AirError seal_statement(void *context, const AirInitial *first, AirSessionDigest *session)
{
    SessionProof *made = context;
    SvStatement *s;
    AirError detail = AIR_OK;
    SvCode e;
    if (stop_asked(made))
        return AIR_ARGUMENT;
    s = calloc(1, sizeof(*s));
    if (!s)
        return AIR_MEMORY;
    memcpy(made->statement.p + made->statement.n - 32, first->digest.bytes, 32);
    e = read_statement(&made->statement, s, &detail);
    made->digest = s->digest;
    *session = s->digest;
    free(s);
    return e ? AIR_FORMAT : AIR_OK;
}

/* Without a complete inventory there is no proof. The commitments use the
   blinders, so the secrets come before them. */
static AirError prove_draft(const SessionWork *w, const BuildGraph *g, const LiveRun *run,
                            const RunOptions *o, SessionDraft *d, SessionProof *made)
{
    AirError e = w->listed ? session_witness(g, run, &w->cache, o, &d->choices, &d->witness) :
                             AIR_WITNESS;
    if (!e)
        e = draw_secrets(random_source, d);
    if (!e)
        e = session_commit(g, run, &d->choices, &d->witness, &d->statement, &d->receipt);
    if (!e) {
        use_links(w, d);
        session_tags(g, &d->receipt, &d->links, &d->tags);
        e = statement_bytes(&w->run, d, &made->statement);
    }
    if (!e && stop_asked(made))
        e = AIR_ARGUMENT;
    if (!e)
        e = air_prove_session(&d->statement, &d->witness, &d->tags, &d->links, seal_statement,
                              made, &made->root, &made->proof, &d->work);
    if (!e)
        e = air_verify_session(&d->statement, &d->tags, &made->digest, &made->root,
                               made->proof.data, made->proof.n);
    return e;
}

/* The draft is cleared before the store, so the entries keep the link blinders.
   Blinder k is that of tag k. A hit writes no entry. */
static void keep_links(const ZkDigest *run, const SessionDraft *d, SessionProof *made)
{
    const BuildGraph *g = &d->witness.graph;
    unsigned i, k = 0;
    for (i = 0; i < g->count; ++i) {
        LinkEntry *l = &made->links.entry[made->links.count];
        if (g->key[i] != i)
            continue;
        if (d->choices.step[i].decision != AIR_HIT) {
            l->key = d->receipt.key[i];
            l->binding = d->receipt.binding[i];
            l->run = *run;
            l->session = made->digest.digest;
            l->slot = i;
            l->blind = d->links.blind[k];
            ++made->links.count;
        }
        ++k;
    }
}

static void drop_proof(SessionProof *made)
{
    free(made->statement.p);
    free(made->proof.data);
    memset(&made->statement, 0, sizeof(made->statement));
    memset(&made->proof, 0, sizeof(made->proof));
    wipe(&made->links, sizeof(made->links));
}

/* After a fault there is no statement and no proof. The mark of an interrupt
   stays. */
static AirError session_prove(const SessionWork *w, const BuildGraph *g, const LiveRun *run,
                              const RunOptions *o, SessionProof *made)
{
    SessionDraft *d = calloc(1, sizeof(*d));
    AirError e = AIR_MEMORY;
    memset(made, 0, sizeof(*made));
    made->stop = o->stop;
    if (d) {
        e = prove_draft(w, g, run, o, d, made);
        if (!e)
            keep_links(&w->run, d, made);
        wipe(d, sizeof(*d));
    }
    free(d);
    if (e)
        drop_proof(made);
    return e;
}

/* One file of a session, in at most two parts. MASK is the one from before the
   store. */
typedef struct {
    const unsigned char *head;
    size_t head_n;
    const unsigned char *body;
    size_t body_n;
    volatile sig_atomic_t *stop;
    const sigset_t *mask;
} SessionFile;

/* The last stop test is when all bytes are on the disk. A later interrupt
   counts as one after the rename. */
static FsCode session_writer(int fd, void *arg)
{
    const SessionFile *f = arg;
    FsCode code = fs_bytes(fd, f->head, f->head_n);
    if (code == FS_OK)
        code = fs_bytes(fd, f->body, f->body_n);
    if (code == FS_OK && fsync(fd))
        code = FS_IO;
    return code == FS_OK && stop_held(f->stop, f->mask) ? FS_IO : code;
}

static FsCode session_file(int state, const char *name)
{
    int fd;
    FsCode code = fs_file(state, name, &fd);
    if (code == FS_OK)
        close(fd);
    return code;
}

static FsCode link_writer(int fd, void *arg)
{
    return fs_bytes(fd, arg, LINK_ENTRY_BYTES);
}

/* The proof file is in its place. So a fault or an interrupt does not change the
   result, and the next entry follows. */
static void store_links(int state, const LinkEntries *links)
{
    unsigned char file[LINK_ENTRY_BYTES];
    char path[LINK_PATH];
    unsigned i;
    for (i = 0; i < links->count; ++i) {
        link_file(&links->entry[i].key, path);
        link_entry_bytes(&links->entry[i], file);
        fs_atomic(state, path, 0600, link_writer, file);
    }
    wipe(file, sizeof(file));
}

/* The caller holds the writer lock. Check both names before writing either
   file. Then a proof present after a late fault came from this store. The link
   entries come before the signals that wait, because one of these can end the
   process. */
static int store_session(int state, const Digest *id, const SessionProof *made)
{
    SignalHold old;
    char statement[96], proof[96];
    unsigned char head[48], *p = head;
    SessionFile s = {NULL, 0, made->statement.p, made->statement.n, made->stop, &old.mask};
    SessionFile b = {head, sizeof(head), made->proof.data, made->proof.n, made->stop, &old.mask};
    int ok;
    p = add_word(add_bytes(p, "KILNPRF1", 8), 1);
    p = add_bytes(p, made->digest.digest.bytes, 32);
    add_word(p, (uint32_t)made->proof.n);
    snprintf(statement, sizeof(statement), "sessions/%s.statement", id->hex);
    snprintf(proof, sizeof(proof), "sessions/%s.proof", id->hex);
    if (session_file(state, statement) != FS_NOT_FOUND ||
        session_file(state, proof) != FS_NOT_FOUND)
        return 0;
    hold_signals(&old);
    ok = fs_atomic(state, statement, 0600, session_writer, &s) == FS_OK &&
         (fs_atomic(state, proof, 0600, session_writer, &b) == FS_OK ||
          session_file(state, proof) == FS_OK);
    if (ok)
        store_links(state, &made->links);
    else
        fs_remove(state, statement);
    release_signals(&old);
    return ok;
}

/* An interrupt ends a write that waits, and then its bytes are lost. So the
   handler runs after the flush. */
void reply_begin(sigset_t *old)
{
    sigset_t held;
    sigemptyset(&held);
    sigaddset(&held, SIGINT);
    sigprocmask(SIG_BLOCK, &held, old);
}

/* A fault of the flush sets the mark of stdout, so it is not lost here. */
void reply_end(const sigset_t *old)
{
    fflush(stdout);
    sigprocmask(SIG_SETMASK, old, NULL);
}

/* A reader gets the build reply before the proof, which takes minutes. Without
   that reply there is no proof. A flush with a fault sets the mark of stdout, so
   the mark shows each fault of that reply. */
static NoProof make_session(const SessionWork *w, const BuildTree *tree, const BuildGraph *g,
                            const LiveRun *run, const RunOptions *o, const Digest *id,
                            SessionProof *made, AirError *fault)
{
    if (!ferror(stdout)) {
        *fault = session_prove(w, g, run, o, made);
        if (made->stopped)
            return NP_STOPPED;
        if (*fault)
            return NP_PROVER;
        if (store_session(tree->state, id, made))
            return NP_NONE;
    }
    return *o->stop ? NP_STOPPED : NP_STORE;
}

/* Test the reasons in the order of the table. Without a complete inventory
   there can be no proof. */
static NoProof no_proof(const SessionWork *w, const BuildGraph *g, const LiveRun *run,
                        AirError *fault)
{
    int over = 0;
    if (run->status == RUN_INTERRUPT)
        return NP_INTERRUPTED;
    if (run->status != RUN_OK)
        return NP_FAILED;
    if (sources_over(g))
        return NP_SOURCES;
    if (w->cache.count > CACHE_LIST)
        return NP_ENTRIES;
    *fault = session_rows(g, &over);
    if (over)
        return NP_ROWS;
    if (candidate_absent(g, run))
        return NP_CANDIDATE;
    if (link_missing(w, g, run))
        return NP_LINK;
    if (!*fault && !w->listed)
        *fault = AIR_WITNESS;
    return *fault ? NP_PROVER : NP_NONE;
}

static void print_reason(const Digest *id, NoProof reason, const char *detail)
{
    const char *quote = detail ? "\"" : "";
    printf("{\"schema\":\"kiln-session-v1\",\"run\":\"%s\",\"result\":\"NoProof\","
           "\"reason\":\"%s\",\"detail\":%s%s%s}\n", id->hex, reason_text(reason),
           quote, detail ? detail : "null", quote);
}

/* On a terminal stdio writes the line at its end, before the flush. So the
   block starts before the first print call. main.c reports a fault of stdout. */
int session_end(SessionWork *w, BuildTree *tree, const BuildGraph *g, const RunOptions *o,
                const LiveRun *run, const char *status)
{
    sigset_t old;
    SessionProof made = {0};
    AirError fault = AIR_OK;
    NoProof reason;
    Digest id, digest;
    air_hex(w->run, &id);
    load_links(tree->state, g, run, w);
    reason = no_proof(w, g, run, &fault);
    if (reason == NP_NONE)
        reason = make_session(w, tree, g, run, o, &id, &made, &fault);
    reply_begin(&old);
    if (reason == NP_NONE) {
        air_hex(made.digest.digest, &digest);
        printf("{\"schema\":\"kiln-session-v1\",\"run\":\"%s\",\"result\":\"Proof\","
               "\"session\":\"%s\"}\n", id.hex, digest.hex);
    } else {
        print_reason(&id, reason, reason == NP_FAILED ? status :
                                  reason == NP_PROVER ? air_error(fault) : NULL);
    }
    reply_end(&old);
    drop_proof(&made);
    wipe(w->link, sizeof(w->link));
    free(w);
    return reason == NP_NONE ? 0 :
           reason == NP_INTERRUPTED || reason == NP_STOPPED ? 130 : 1;
}
