/* S12 U6: the reader of the MCP command, and the command. No proof is made. Each
   check has its own process with a time limit, so a crash or an endless loop is
   one failed check.
   Exit 0: all checks passed. Exit 1: a check failed. Exit 2: the setup has a
   fault, and the test has no result. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "../../src/database.h"
#include "../../src/air_internal.h"
#include "../../src/runtime.h"

/* The test stands between the command and its input, its memory and its output.
   The headers come first, so the macros do not change a declaration. */
static ssize_t counted_read(int fd, void *p, size_t n);
static int hooked_pselect(int n, fd_set *in, fd_set *out, fd_set *err, const struct timespec *limit, const sigset_t *mask);
static void *faulty_realloc(void *p, size_t n, const char *function);
static int hooked_fflush(FILE *f);
static void *faulty_calloc(size_t n, size_t size);
static AirError hooked_shape(const AirStatement *s, AirShape *shape);
static AirError fake_session(const AirStatement *s, const AirTags *tags, const AirSessionDigest *session,
                             const AirInitial *first, const unsigned char *data, size_t n);
#define read(fd, p, n) counted_read(fd, p, n)
#define pselect(n, in, out, err, limit, mask) hooked_pselect(n, in, out, err, limit, mask)
#define realloc(p, n) faulty_realloc(p, n, __func__)
#include "../../src/command.c"
#undef read
#undef pselect
#undef realloc
#define fflush(f) hooked_fflush(f)
#define calloc(n, size) faulty_calloc(n, size)
#define air_shape(s, shape) hooked_shape(s, shape)
#define air_verify_session(s, tags, session, first, data, n) fake_session(s, tags, session, first, data, n)
#include "../../src/runproof.c"
#undef fflush
#undef calloc
#undef air_shape
#undef air_verify_session
/* kernel.h has a different `fault`. */
#define fault harness_fault
#include "harness.h"

enum {
    NO_RESULT = 2,       /* the exit after a setup fault */
    LIMIT = 20,          /* seconds for one check */
    CAP = 9747664,       /* bytes of a line, see docs/SESSION.md */
    BLOCK = 65536,
    NAMES = 1000000,
    NAME_BYTES = 9,      /* a comma, a name of 4 characters and the value 0 */
    OPEN_ARRAYS = 4000000,
    LONG_ID = 5000000,
    PIPE_ID = 200000,    /* the reply with this id is longer than a pipe */
    REPLY_MS = 10000,    /* for one start of langc */
    QUIET_MS = 200,      /* no byte comes in this time */
    RUN_AT = 12,         /* the run identifier in a statement */
    LENGTH_AT = 44,      /* the length word of the S9 statement in it */
    RECORDS = 3,         /* the most records of one check */
    SHOWN = 120          /* bytes of a wrong text */
};

#define VERSION "io.modelcontextprotocol/protocolVersion"
#define TEXT(s) s, sizeof(s) - 1
#define ID(token) TEXT("{\"jsonrpc\":\"2.0\",\"id\":" token ",\"method\":\"tools/list\"}")

/* The exact bytes of a request, with no LF. */
#define CAPABLE "io.modelcontextprotocol/clientCapabilities"
#define PARAMS(id, method, params) "{\"jsonrpc\":\"2.0\",\"id\":" id ",\"method\":\"" method "\",\"params\":" params "}"
#define WITH_META(id, method, meta) PARAMS(id, method, "{\"_meta\":" meta "}")
#define REQUEST(id, method) WITH_META(id, method, "{" MCP_META "}")
/* More members of `_meta` can follow, then three braces. */
#define META_OPEN(id, method) "{\"jsonrpc\":\"2.0\",\"id\":" id ",\"method\":\"" method "\",\"params\":{\"_meta\":{" MCP_META
/* META is a member with its comma, or nothing. */
#define CALLING(id, method, meta, name, arguments) \
    PARAMS(id, method, "{" meta "\"name\":\"" name "\",\"arguments\":" arguments "}")
#define META "\"_meta\":{" MCP_META "},"
#define STRINGS "{\"statement\":\"AAAA\",\"proof\":\"AAAA\"}"
#define GOOD(id) CALLING(id, "tools/call", META, "verify", STRINGS)
#define OF_VERSION(v) "{\"" VERSION "\":" v ",\"" CAPABLE "\":{}}"
#define CALL_OF(v) CALLING("1", "tools/call", "\"_meta\":" OF_VERSION(v) ",", "verify", STRINGS)
#define NO_PARAMS(id, method) "{\"jsonrpc\":\"2.0\",\"id\":" id ",\"method\":\"" method "\"}"

/* The requests of the older form. */
#define CLIENT "\"clientInfo\":{\"name\":\"t\",\"version\":\"1\"}"
#define INIT_OF(id, fields) PARAMS(id, "initialize", "{" fields "}")
#define INIT(id, v) INIT_OF(id, "\"protocolVersion\":\"" v "\",\"capabilities\":{}," CLIENT)
#define OLD_CALL(id) CALLING(id, "tools/call", "", "verify", STRINGS)
/* Five calls with wrong `params`: absent, an array, no name, the name 7, and `arguments` that is an array. */
#define FIVE(meta) NO_PARAMS("71", "tools/call") "\n" PARAMS("72", "tools/call", "[]") "\n" \
    PARAMS("73", "tools/call", "{" meta "\"arguments\":" STRINGS "}") "\n" \
    PARAMS("74", "tools/call", "{" meta "\"name\":7,\"arguments\":" STRINGS "}") "\n" \
    CALLING("75", "tools/call", meta, "verify", "[]") "\n"

/* The exact bytes of a reply, with its LF. */
#define REPLY(id, rest) "{\"jsonrpc\":\"2.0\",\"id\":" id "," rest "}\n"
#define ERR(id, code, message) REPLY(id, "\"error\":{\"code\":" code ",\"message\":\"" message "\"}")
#define NO_JSON ERR("null", "-32700", "Parse error")
#define NO_REQUEST ERR("null", "-32600", "Invalid Request")
#define NO_METHOD(id) ERR(id, "-32601", "Method not found")
#define BAD_PARAMS(id) ERR(id, "-32602", "Invalid params")
#define VER(id, requested) REPLY(id, "\"error\":{\"code\":-32022,\"message\":\"Unsupported protocol version\"," \
    "\"data\":{\"supported\":[\"2026-07-28\"],\"requested\":" requested "}}")
#define NO_MEMORY ERR("null", "-32603", "Internal error")
#define WRONG "\"content\":[{\"type\":\"text\",\"text\":\"" \
    "verify takes two arguments, statement and proof. Each one is a string with the base64 of a file. " \
    "No other argument is permitted.\"}],\"isError\":true"
#define BAD(id) REPLY(id, "\"result\":{\"resultType\":\"complete\"," WRONG "}")
#define TOOL "{\"name\":\"verify\",\"description\":\"Check the proof of a kiln-lang session against its statement. " \
    "Each argument is a string with the base64 of a file. Write the base64 with no JSON escapes.\"," \
    "\"inputSchema\":{\"type\":\"object\"," \
    "\"properties\":{\"statement\":{\"type\":\"string\"},\"proof\":{\"type\":\"string\"}}," \
    "\"required\":[\"statement\",\"proof\"],\"additionalProperties\":false}," \
    "\"annotations\":{\"destructiveHint\":false,\"openWorldHint\":false}}"
#define LIST(id) REPLY(id, "\"result\":{\"resultType\":\"complete\",\"ttlMs\":0,\"cacheScope\":\"private\"," \
    "\"tools\":[" TOOL "]}")
#define SERVER_NAME "kiln-lang"
#define SERVER_VERSION "0.0.0"
#define SERVER "{\"name\":\"" SERVER_NAME "\",\"version\":\"" SERVER_VERSION "\"}"
#define DISCOVERED(id) REPLY(id, "\"result\":{\"resultType\":\"complete\",\"ttlMs\":0,\"cacheScope\":\"private\"," \
    "\"supportedVersions\":[\"2026-07-28\"],\"capabilities\":{\"tools\":{}}," \
    "\"_meta\":{\"io.modelcontextprotocol/serverInfo\":" SERVER "}}")

/* The replies of the older form. */
#define STARTED(id, v) REPLY(id, "\"result\":{\"protocolVersion\":\"" v "\",\"capabilities\":{\"tools\":{}}," \
    "\"serverInfo\":" SERVER "}")
#define OLD_LIST(id) REPLY(id, "\"result\":{\"tools\":[" TOOL "]}")
#define OLD_BAD(id) REPLY(id, "\"result\":{" WRONG "}")
#define FIVE_BAD BAD_PARAMS("71") BAD_PARAMS("72") BAD_PARAMS("73") BAD_PARAMS("74") BAD_PARAMS("75")

/* The three blanks of a line, and an object with all of them between its tokens. */
#define BLANK " \t\r"
#define SPACED_ARRAY "[" BLANK "1" BLANK "," BLANK "2" BLANK "]"
#define SPACED "{" BLANK "\"a\"" BLANK ":" BLANK SPACED_ARRAY BLANK "," BLANK "\"b\"" BLANK ":" BLANK "3" BLANK "}"

typedef enum { OF_STATEMENT, OF_PROOF, OF_SLASHES, FILE_KINDS } FileKind;

/* The name is the first member of each row. */
typedef struct { const char *name, *token; } TokenRow;
typedef struct { const char *name, *text; size_t n; JsonCode want; } CheckRow;
typedef struct { const char *name; unsigned levels; JsonCode want; } DepthRow;
typedef struct { const char *name, *token, *ascii; int want; } IsRow;
typedef struct { const char *name, *object, *names[2], *want[2]; unsigned total; } MemberRow;
/* At `at` in the base64 of a file, `put` replaces `cut` characters. */
typedef struct { const char *name; FileKind of; size_t at, cut; const char *put; int want; } DecodeRow;
typedef struct { const char *name; int (*run)(void); } PlainRow;
typedef int (*Check)(const void *row);

/* Each token is an id and also the version in `_meta`. */
static const TokenRow tokens[] = {
    {"X12 e-acute in raw UTF-8", "\"\xc3\xa9\""}, {"X12 \\u00e9\\/", "\"\\u00e9\\/\""},
    {"X12 1.50", "1.50"}, {"X12 1E+2", "1E+2"}, {"X12 12345678901234567890", "12345678901234567890"},
    {"X12 -1", "-1"}, {"X12 \\uABCD\\u00EF", "\"\\uABCD\\u00EF\""}, {"X12 \\b\\f\\n\\r\\t", "\"\\b\\f\\n\\r\\t\""},
    {"X12 1e-2", "1e-2"}, {"X12 an escaped backslash before the closing quote", "\"\\\\\""},
    {"X12 the empty string", "\"\""}, {"X14 a surrogate pair", "\"\\ud83d\\ude00\""},
    {"X15 a\\u0000b", "\"a\\u0000b\""}
};

#define ONE(x) "\"" x "\":0,"
#define EIGHT(x) ONE(x "0") ONE(x "1") ONE(x "2") ONE(x "3") ONE(x "4") ONE(x "5") ONE(x "6") ONE(x "7")
static const CheckRow lines[] = {
    {"X13 the overlong form c0 af", ID("\"\xc0\xaf\""), JSON_SYNTAX},
    {"X13 the surrogate ed a0 80", ID("\"\xed\xa0\x80\""), JSON_SYNTAX},
    {"X13 f4 90 80 80 is over U+10FFFF", ID("\"\xf4\x90\x80\x80\""), JSON_SYNTAX},
    {"X13 e2 82 and the end of the string", ID("\"\xe2\x82\""), JSON_SYNTAX},
    {"X13 e2 82 and the end of the line", TEXT("{\"id\":\"\xe2\x82"), JSON_SYNTAX},
    {"X13 a byte order mark", TEXT("\xef\xbb\xbf{\"id\":1}"), JSON_SYNTAX},
    {"X13 a raw NUL in a string", ID("\"a\0b\""), JSON_SYNTAX},
    {"X13 a raw NUL after the object", TEXT("{\"id\":1}\0"), JSON_SYNTAX},
    {"X13 the byte 01 in a string", ID("\"\x01\""), JSON_SYNTAX},
    {"X13 the byte 1f in a string", ID("\"\x1f\""), JSON_SYNTAX},
    {"X13 a raw tab in a string", ID("\"\t\""), JSON_SYNTAX},
    {"X13 the byte 80 with no first byte", ID("\"\x80\""), JSON_SYNTAX}, {"X13 \\x", ID("\"\\x\""), JSON_SYNTAX},
    {"X13 a backslash and a raw NUL", ID("\"\\\0\""), JSON_SYNTAX}, {"X13 \\u00g0", ID("\"\\u00g0\""), JSON_SYNTAX},
    {"X13 the overlong form e0 80 af", ID("\"\xe0\x80\xaf\""), JSON_SYNTAX},
    {"X13 the overlong form f0 80 80 af", ID("\"\xf0\x80\x80\xaf\""), JSON_SYNTAX},
    {"X13 the surrogate ed bf bf", ID("\"\xed\xbf\xbf\""), JSON_SYNTAX},
    {"X13 f8 90 80 80", ID("\"\xf8\x90\x80\x80\""), JSON_SYNTAX},
    {"X13 the first byte c3 two times", ID("\"\xc3\xc3\""), JSON_SYNTAX},
    {"X13 the first and the last code point of 2, 3 and 4 bytes, and those next to the surrogates",
     ID("\"\xc2\x80\xdf\xbf\xe0\xa0\x80\xed\x9f\xbf\xee\x80\x80\xef\xbf\xbf\xf0\x90\x80\x80\xf4\x8f\xbf\xbf\""), JSON_OK},
    {"X13 01", ID("01"), JSON_SYNTAX}, {"X13 1.", ID("1."), JSON_SYNTAX}, {"X13 1e", ID("1e"), JSON_SYNTAX},
    {"X13 +1", ID("+1"), JSON_SYNTAX}, {"X13 NaN", ID("NaN"), JSON_SYNTAX},
    {"X13 true, false and null", ID("[true,false,null]"), JSON_OK},
    {"X13 blanks between all tokens", TEXT(BLANK SPACED BLANK), JSON_OK},
    {"X13 [1}", ID("[1}"), JSON_SYNTAX},
    /* Two digits: with one, a reader that skips any byte as the comma or the colon finds no value. */
    {"X13 [1 22]", ID("[1 22]"), JSON_SYNTAX}, {"X13 {\"a\" 11}", ID("{\"a\" 11}"), JSON_SYNTAX},
    {"X13 a comma before the end of an object", ID("{\"a\":1,}"), JSON_SYNTAX},
    {"X13 a form feed between two tokens", ID("[1,\f2]"), JSON_SYNTAX},
    {"X13 a name with no first quote", ID("{a\":1}"), JSON_SYNTAX},
    {"X13 {\"a\":1]", ID("{\"a\":1]"), JSON_SYNTAX}, {"X13 [1,]", ID("[1,]"), JSON_SYNTAX},
    {"X13 two values", TEXT("{\"id\":1} {\"id\":2}"), JSON_SYNTAX},
    {"X14 \\ud800", ID("\"\\ud800\""), JSON_SYNTAX}, {"X14 \\udc00", ID("\"\\udc00\""), JSON_SYNTAX},
    {"X14 \\ud800\\u0041", ID("\"\\ud800\\u0041\""), JSON_SYNTAX},
    {"X14 \\ud800\\ue000", ID("\"\\ud800\\ue000\""), JSON_SYNTAX},
    {"X16 two id", TEXT("{\"id\":1,\"method\":\"tools/list\",\"id\":2}"), JSON_NAMES},
    {"X16 two id with an object between them", TEXT("{\"id\":1,\"params\":{\"a\":1},\"id\":2}"), JSON_NAMES},
    {"X16 id and \\u0069d", TEXT("{\"id\":1,\"method\":\"tools/list\",\"\\u0069d\":2}"), JSON_NAMES},
    {"X16 a raw and an escaped U+1F600", TEXT("{\"\xf0\x9f\x98\x80\":1,\"\\ud83d\\ude00\":2}"), JSON_NAMES},
    {"X16 two proof",
     TEXT("{\"id\":1,\"params\":{\"arguments\":{\"statement\":\"\",\"proof\":\"\",\"proof\":\"\"}}}"), JSON_NAMES},
    {"X16 equal names deep in _meta",
     TEXT("{\"id\":1,\"params\":{\"_meta\":{\"a\":{\"b\":[{\"c\":0,\"c\":1}]}}}}"), JSON_NAMES},
    {"X15 three names that differ only at or after a \\u0000",
     TEXT("{\"a\":1,\"a\\u0000b\":2,\"a\\u0000c\":3}"), JSON_OK},
    {"X16 two id after 64 other names", TEXT("{" EIGHT("a") EIGHT("b") EIGHT("c") EIGHT("d") EIGHT("e") EIGHT("f")
     EIGHT("g") EIGHT("h") "\"id\":1,\"id\":2}"), JSON_NAMES},
    {"X16 equal names and a cut line", TEXT("{\"id\":1,\"id\":2,\"method\":\"ping\""), JSON_SYNTAX},
    {"X16 the same name in different objects",
     TEXT("{\"id\":1,\"a\":{\"id\":1},\"b\":{\"id\":1},\"c\":[{\"id\":1},{\"id\":1}]}"), JSON_OK}
};

static const DepthRow depths[] = {{"X18 64 levels", 64, JSON_OK}, {"X18 65 levels", 65, JSON_SYNTAX}};

static const IsRow names[] = {
    {"X12 \\b\\f\\n\\r\\t is the five characters", "\"\\b\\f\\n\\r\\t\"", "\b\f\n\r\t", 1},
    {"X15 tools/list\\u0000 is not tools/list", "\"tools/list\\u0000\"", "tools/list", 0},
    {"X15 verify\\u0000 is not verify", "\"verify\\u0000\"", "verify", 0},
    {"X15 verif is not verify", "\"verif\"", "verify", 0},
    {"X45 tools\\/call is tools/call", "\"tools\\/call\"", "tools/call", 1},
    {"X45 \\u0076erify is verify", "\"\\u0076erify\"", "verify", 1}
};

static const MemberRow members[] = {
    {"X13 the members with blanks between all tokens", SPACED, {"a", "b"}, {SPACED_ARRAY, "3"}, 2},
    {"X15 the name proof\\u0000 is not proof", "{\"statement\":\"a\",\"proof\\u0000\":\"b\"}",
     {"statement", "proof"}, {"\"a\"", NULL}, 2},
    {"X16 the same name in an inner object", "{\"a\":{\"id\":1},\"id\":2}", {"id", "a"}, {"2", "{\"id\":1}"}, 2},
    {"X16 brackets in a string of an inner object", "{\"a\":{\"b\":\"}]\"},\"id\":2}", {"id", "a"}, {"2", "{\"b\":\"}]\"}"}, 2},
    {"X45 one escaped letter in statement and proof", "{\"st\\u0061tement\":\"a\",\"pr\\u006fof\":\"b\"}",
     {"statement", "proof"}, {"\"a\"", "\"b\""}, 2},
    {"X45 \\/ in a name of _meta", "{\"x\":\"\\\"}\",\"io.modelcontextprotocol\\/protocolVersion\":[1,2]}",
     {VERSION, "absent"}, {"[1,2]", NULL}, 2}
};

static const DecodeRow texts[] = {
    {"M01 the base64 of A", OF_STATEMENT, 0, 0, "", 1}, {"M01 the base64 of W(A)", OF_PROOF, 0, 0, "", 1},
    {"M19 no padding", OF_STATEMENT, 883, 1, "", 0}, {"M19 AA=A", OF_PROOF, 67, 1, "A", 0},
    {"M19 AA==AAAA", OF_PROOF, 68, 0, "AAAA", 0}, {"M19 A===", OF_PROOF, 65, 1, "=", 0},
    {"M22a four spaces", OF_STATEMENT, 4, 0, "    ", 0},
    {"M22b \\n", OF_STATEMENT, 884, 0, "\\n", 0}, {"M22c \\r\\n", OF_PROOF, 68, 0, "\\r\\n", 0},
    {"M23a 7u5=", OF_STATEMENT, 882, 1, "5", 0}, {"M23b AB==", OF_PROOF, 65, 1, "B", 0},
    {"X15 four \\u0000 after a full group", OF_STATEMENT, 4, 0, "\\u0000\\u0000\\u0000\\u0000", 0},
    {"X45 one letter as \\u0053", OF_STATEMENT, 0, 1, "\\u0053", 1},
    {"X45 one / as \\/", OF_SLASHES, 71, 1, "\\/", 1}
};

static Blob file[FILE_KINDS], coded[FILE_KINDS]; /* the bytes and their base64 */
static unsigned checks, failures;
static const char *group = ""; /* the first word of the name of each check */
static LineReader reader;
static sigset_t open_mask;
static volatile sig_atomic_t stopped;
static struct {
    size_t piece;   /* the most bytes of one read, or 0 */
    size_t stop_at; /* SIGINT comes after more bytes than this, or 0 */
    size_t total;
} input;

/* What the test does inside of the command. A check sets it before the start. */
static struct {
    void (*prepare)(void);      /* before the command */
    void (*before_wait)(void);  /* at the first pselect */
    void (*before_flush)(void); /* at the second fflush: the first one is after the read of the line and has no bytes */
    void (*before_exit)(void);  /* after the command, so after file_end */
    const char *no_memory_in;   /* the first realloc of this function fails */
    unsigned no_read_at;        /* this read gives EIO, or 0 */
    int no_wait;                /* each pselect gives EBADF */
    void (*in_check)(void);     /* in step 7 */
    int no_work;                /* the first calloc of runproof.c fails */
    AirError shape, check;      /* the first answer of air_shape and of step 7, or AIR_OK */
} hook;
static int ready[2]; /* the command writes here when it is at a hook */

int kiln_main(int argc, char **argv);

/* A setup fault is not a result of a check. */
static void need(int ok, const char *what)
{
    if (ok)
        return;
    printf("SETUP FAULT in %s: %s\n", what, fault[0] ? fault : "no more data");
    exit(NO_RESULT);
}

static void run_check(const char *name, Check check, const void *row)
{
    int status = 0, ok;
    pid_t pid, got;
    fflush(stdout);
    pid = fork();
    need(pid >= 0 || setup_fault("cannot fork", name), "check");
    if (!pid) {
        alarm(LIMIT);
        ok = check(row);
        fflush(stdout);
        _exit(!ok);
    }
    do {
        got = waitpid(pid, &status, 0);
    } while (got < 0 && errno == EINTR);
    need(got == pid || setup_fault("cannot wait", name), "check");
    if (WIFEXITED(status) && WEXITSTATUS(status) == NO_RESULT)
        exit(NO_RESULT);
    if (WIFSIGNALED(status))
        printf("    signal %d%s\n", WTERMSIG(status), WTERMSIG(status) == SIGALRM ? ", the time limit" : "");
    ok = WIFEXITED(status) && !WEXITSTATUS(status);
    ++checks;
    failures += !ok;
    printf("%s %s%s\n", ok ? "PASS" : "FAIL", group, name);
}

static void run_rows(const void *rows, size_t size, size_t count, Check check)
{
    const char *at = rows;
    size_t i;
    for (i = 0; i < count; ++i, at += size)
        run_check(*(const char *const *)(const void *)at, check, at);
}
#define RUN(rows, check) run_rows(rows, sizeof(*(rows)), sizeof(rows)/sizeof(*(rows)), check)

/* A copy whose end is at a page with no access. A read past the end stops the check. */
static unsigned char *fenced(const void *p, size_t n)
{
    size_t page = (size_t)sysconf(_SC_PAGESIZE), room = (n + page - 1)/page*page;
    unsigned char *map = mmap(NULL, room + page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    need(map != MAP_FAILED && !mprotect(map + room, page, PROT_NONE), "a copy with a fence");
    return memcpy(map + room - n, p, n);
}

/* Put `to` in the place of each `from`. Give the number of places, or 0 after a fault. */
static unsigned replace(Blob *b, const char *from, const char *to)
{
    Blob out = {NULL, 0};
    size_t i = 0, n = strlen(from);
    unsigned places = 0;
    int ok = 1;
    while (ok && i < b->n) {
        int hit = n <= b->n - i && !memcmp(b->p + i, from, n);
        ok = hit ? text_add(&out, to) : blob_add(&out, b->p + i, 1);
        i += hit ? n : 1;
        places += (unsigned)hit;
    }
    blob_free(b);
    *b = out;
    return ok ? places : 0;
}

static int code_is(const char *const *text, unsigned count, const char *function, unsigned got, unsigned want)
{
    if (got != want)
        printf("    %s gives %s, want %s\n", function, got < count ? text[got] : "no known code", text[want]);
    return got == want;
}

static int check_is(const void *line, size_t n, JsonCode want, JsonSlice *value)
{
    static const char *const text[] = {"JSON_OK", "JSON_SYNTAX", "JSON_NAMES", "JSON_MEMORY"};
    return code_is(text, 4, "json_check", json_check(fenced(line, n), n, value), want);
}

static int answer_is(const char *function, int got, int want)
{
    if (got != want)
        printf("    %s gives %d, want %d\n", function, got, want);
    return got == want;
}

/* Find names in one object. Each token has the given text, or it is absent for NULL. */
static int members_are(const JsonSlice *object, const char *const *name, const char *const *want,
                       unsigned count, unsigned total)
{
    JsonSlice out[2];
    unsigned i;
    int ok;
    memset(out, 0xff, sizeof(out));
    ok = answer_is("json_members", (int)json_members(object, name, count, out), (int)total);
    for (i = 0; ok && i < count; ++i) {
        ok = want[i] ? out[i].p && out[i].n == strlen(want[i]) && !memcmp(out[i].p, want[i], out[i].n) : !out[i].p;
        if (!ok)
            printf("    the token of %s is wrong\n", name[i]);
    }
    return ok;
}

/* Take the token of one name in an object with `total` members. */
static int member(const JsonSlice *object, const char *name, unsigned total, JsonSlice *out)
{
    int ok = answer_is("json_members", (int)json_members(object, &name, 1, out), (int)total);
    if (ok && !out->p)
        printf("    %s is absent\n", name);
    return ok && out->p;
}

static int token_check(const void *row)
{
    static const char *const id[] = {"id", "cursor"}, *const version[] = {VERSION};
    const TokenRow *t = row;
    const char *want[] = {t->token, NULL};
    Blob line = {NULL, 0};
    JsonSlice value, params, meta;
    need(text_add(&line, "{\"jsonrpc\":\"2.0\",\"id\":") && text_add(&line, t->token)
         && text_add(&line, ",\"method\":\"tools/list\",\"params\":{\"_meta\":{\"" VERSION "\":")
         && text_add(&line, t->token) && text_add(&line, "}}}"), "line");
    return check_is(line.p, line.n, JSON_OK, &value) && members_are(&value, id, want, 2, 4)
        && member(&value, "params", 4, &params) && member(&params, "_meta", 1, &meta)
        && members_are(&meta, version, want, 1, 1);
}

static int line_check(const void *row)
{
    const CheckRow *c = row;
    JsonSlice value;
    return check_is(c->text, c->n, c->want, &value);
}

/* The outer object, params and _meta are 3 of the levels. */
static void depth_line(Blob *line, unsigned levels)
{
    need(text_add(line, META_OPEN("18", "tools/list") ",\"x\":") && blob_fill(line, '[', levels - 3)
         && blob_fill(line, ']', levels - 3) && text_add(line, "}}}"), "line");
}

static int depth_check(const void *row)
{
    const DepthRow *d = row;
    Blob line = {NULL, 0};
    JsonSlice value;
    depth_line(&line, d->levels);
    return check_is(line.p, line.n, d->want, &value);
}

static int open_arrays(void)
{
    Blob line = {NULL, 0};
    JsonSlice value;
    need(blob_fill(&line, '[', OPEN_ARRAYS), "line");
    return check_is(line.p, line.n, JSON_SYNTAX, &value);
}

/* The multiplier is odd, so the names of 20 bits are different. They are not in order. */
static void names_line(Blob *line)
{
    static const char letters[] = "abcdefghijklmnopqrstuvwxyz012345";
    unsigned i, k, j;
    need(text_add(line, META_OPEN("17", "tools/list")) && blob_grow(line, NAMES*NAME_BYTES), "line");
    for (i = 0; i < NAMES; ++i) {
        char one[] = ",\"....\":0";
        for (k = i*40503u, j = 2; j < 6; ++j, k >>= 5)
            one[j] = letters[k & 31];
        memcpy(line->p + line->n, one, NAME_BYTES);
        line->n += NAME_BYTES;
    }
    need(text_add(line, "}}}") && line->n <= CAP, "line");
}

static int many_names(void)
{
    Blob line = {NULL, 0};
    JsonSlice value, params, meta;
    names_line(&line);
    return check_is(line.p, line.n, JSON_OK, &value) && member(&value, "params", 4, &params)
        && member(&params, "_meta", 1, &meta) && member(&meta, VERSION, NAMES + 2, &value);
}

static int is_check(const void *row)
{
    const IsRow *r = row;
    JsonSlice token;
    token.n = strlen(r->token);
    token.p = fenced(r->token, token.n);
    return answer_is("json_is", json_is(&token, r->ascii), r->want);
}

static int member_check(const void *row)
{
    const MemberRow *r = row;
    JsonSlice object;
    object.n = strlen(r->object);
    object.p = fenced(r->object, object.n);
    return members_are(&object, r->names, r->want, 2, r->total);
}

/* Decode a string token. For a good one, compare the bytes. */
static int decoded_is(JsonSlice *token, int want, const Blob *bytes)
{
    int ok = answer_is("base64_decode", base64_decode(token), want);
    int same = !ok || !want || (token->n == bytes->n && !memcmp(token->p, bytes->p, bytes->n));
    if (!same)
        printf("    the decoded bytes differ\n");
    return ok && same;
}

/* The base64 of a file with the edit of the row. */
static void edited(const DecodeRow *r, Blob *out)
{
    const Blob *from = &coded[r->of];
    need(r->at + r->cut <= from->n && blob_add(out, from->p, r->at) && text_add(out, r->put)
         && blob_add(out, from->p + r->at + r->cut, from->n - r->at - r->cut), "base64");
}

static int decode_check(const void *row)
{
    const DecodeRow *r = row;
    Blob text = {NULL, 0};
    JsonSlice token;
    need(text_add(&text, "\""), "base64");
    edited(r, &text);
    need(text_add(&text, "\""), "base64");
    token.n = text.n;
    token.p = fenced(text.p, text.n);
    return decoded_is(&token, r->want, &file[r->of]);
}

/* A call with escapes in the method, in the names and in the two texts. The two texts
   start with S0l. */
static void escaped_line(Blob *line, const Blob *statement, const Blob *proof)
{
    need((call_line(line, "1", statement, proof) && replace(line, "/", "\\/")
          && replace(line, "\"S0l", "\"\\u00530l") == 2 && replace(line, "\"verify\"", "\"\\u0076erify\"") == 1
          && replace(line, "\"statement\"", "\"st\\u0061tement\"") == 1
          && replace(line, "\"proof\"", "\"pr\\u006fof\"") == 1) || setup_fault("cannot edit", "the call"), "line");
}

static int escaped_call(void)
{
    Blob line = {NULL, 0};
    JsonSlice value, method, params, meta, token, name, arguments, statement, proof;
    escaped_line(&line, &coded[OF_STATEMENT], &coded[OF_SLASHES]);
    return check_is(line.p, line.n, JSON_OK, &value) && member(&value, "method", 4, &method)
        && answer_is("json_is", json_is(&method, "tools/call"), 1) && member(&value, "params", 4, &params)
        && member(&params, "_meta", 3, &meta) && member(&meta, VERSION, 2, &token)
        && answer_is("json_is", json_is(&token, "2026-07-28"), 1) && member(&params, "name", 3, &name)
        && answer_is("json_is", json_is(&name, "verify"), 1) && member(&params, "arguments", 3, &arguments)
        && member(&arguments, "statement", 2, &statement) && member(&arguments, "proof", 2, &proof)
        && decoded_is(&statement, 1, &file[OF_STATEMENT]) && decoded_is(&proof, 1, &file[OF_SLASHES]);
}

static ssize_t counted_read(int fd, void *p, size_t n)
{
    static unsigned calls;
    size_t before = input.total;
    ssize_t got;
    if (++calls == hook.no_read_at) {
        errno = EIO;
        return -1;
    }
    got = read(fd, p, input.piece && n > input.piece ? input.piece : n);
    input.total += got > 0 ? (size_t)got : 0;
    if (input.stop_at && before <= input.stop_at && input.total > input.stop_at)
        kill(getpid(), SIGINT);
    return got;
}

static int hooked_pselect(int n, fd_set *in, fd_set *out, fd_set *err, const struct timespec *limit, const sigset_t *mask)
{
    void (*act)(void) = hook.before_wait;
    hook.before_wait = NULL;
    if (act)
        act();
    if (hook.no_wait) {
        errno = EBADF;
        return -1;
    }
    return pselect(n, in, out, err, limit, mask);
}

static void *faulty_realloc(void *p, size_t n, const char *function)
{
    if (!hook.no_memory_in || strcmp(hook.no_memory_in, function))
        return realloc(p, n);
    hook.no_memory_in = NULL;
    errno = ENOMEM;
    return NULL;
}

static int hooked_fflush(FILE *f)
{
    static unsigned calls;
    if (++calls == 2 && hook.before_flush)
        hook.before_flush();
    return fflush(f);
}

static void *faulty_calloc(size_t n, size_t size)
{
    int fails = hook.no_work;
    hook.no_work = 0;
    return fails ? NULL : calloc(n, size);
}

static AirError hooked_shape(const AirStatement *s, AirShape *shape)
{
    AirError once = hook.shape;
    hook.shape = AIR_OK;
    return once ? once : air_shape(s, shape);
}

/* Step 7 with no real proof. The bytes 00 and ff ff ff are the good proofs. */
static AirError fake_session(const AirStatement *s, const AirTags *tags, const AirSessionDigest *session,
                             const AirInitial *first, const unsigned char *data, size_t n)
{
    static const unsigned char ones[3] = {255, 255, 255};
    AirError once = hook.check;
    (void)s; (void)tags; (void)session; (void)first;
    hook.check = AIR_OK;
    if (hook.in_check)
        hook.in_check();
    if (once)
        return once;
    return (n == 1 && !data[0]) || (n == 3 && !memcmp(data, ones, 3)) ? AIR_OK : AIR_CONSTRAINT;
}

/* b: the command blocks SIGINT here. o: SIGINT is open. */
static void tell(void)
{
    sigset_t now;
    char c;
    sigprocmask(SIG_BLOCK, NULL, &now);
    c = sigismember(&now, SIGINT) ? 'b' : 'o';
    if (write(ready[1], &c, 1) != 1)
        _exit(127);
}

static void interrupt_self(void)
{
    kill(getpid(), SIGINT);
}

static void tell_and_interrupt(void)
{
    tell();
    interrupt_self();
}

static void on_interrupt(int number)
{
    (void)number;
    stopped = 1;
}

/* The state of the command before its first line. */
static void reader_start(void)
{
    struct sigaction action;
    sigset_t held;
    memset(&action, 0, sizeof(action));
    action.sa_handler = on_interrupt;
    sigemptyset(&action.sa_mask);
    sigemptyset(&held);
    sigaddset(&held, SIGINT);
    need(!sigaction(SIGINT, &action, NULL) && !sigprocmask(SIG_BLOCK, &held, &open_mask), "interrupt");
    sigdelset(&open_mask, SIGINT);
    memset(&reader, 0, sizeof(reader));
    reader.cap = CAP;
}

static void write_all(int fd, const Blob *b)
{
    size_t done = 0;
    ssize_t k = 1;
    while (done < b->n && k > 0) {
        k = write(fd, b->p + done, b->n - done);
        done += k > 0 ? (size_t)k : 0;
    }
    need(done == b->n, "writer");
}

/* A second process writes the parts to standard input, with a pause between two of
   them. An endless one repeats the last part until SIGPIPE. */
static void feed(const Blob *part, unsigned count, int endless)
{
    const struct timespec pause = {0, 100000000};
    int fd[2] = {-1, -1};
    unsigned i;
    pid_t pid;
    need(!pipe(fd) && fd[0] > 2 && fd[1] > 2, "pipe");
    pid = fork();
    need(pid >= 0, "writer");
    if (!pid) {
        alarm(LIMIT);
        signal(SIGPIPE, SIG_DFL);
        close(fd[0]);
        for (i = 0; i < count; ++i) {
            if (i)
                nanosleep(&pause, NULL);
            write_all(fd[1], part + i);
        }
        while (endless)
            write_all(fd[1], part + count - 1);
        _exit(0);
    }
    need(dup2(fd[0], 0) == 0 && !close(fd[0]) && !close(fd[1]), "pipe");
    reader_start();
}

static int line_is(LineCode want, const void *p, size_t n)
{
    static const char *const text[] = {"LINE_OK", "LINE_LONG", "LINE_MEMORY", "LINE_END", "LINE_FAULT", "LINE_STOP"};
    int ok = code_is(text, 6, "line_read", line_read(&reader, &open_mask, &stopped), want);
    int same = !ok || want != LINE_OK || (reader.line.n == n && !memcmp(reader.line.p, p, n));
    if (!same)
        printf("    the line has %lu bytes, want %lu, or its bytes differ\n", (unsigned long)reader.line.n, (unsigned long)n);
    return ok && same;
}

static int text_is(const char *text)
{
    return line_is(LINE_OK, text, strlen(text));
}

#define FIRST "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\"}"
#define SECOND "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}"

static int two_lines(void)
{
    Blob part = {NULL, 0};
    need(text_add(&part, FIRST "\n" SECOND "\n"), "line");
    feed(&part, 1, 0);
    return text_is(FIRST) && text_is(SECOND) && line_is(LINE_END, NULL, 0);
}

static int byte_by_byte(void)
{
    Blob part = {NULL, 0};
    int ok;
    need(text_add(&part, FIRST "\n" SECOND "\n"), "line");
    feed(&part, 1, 0);
    input.piece = 1;
    ok = text_is(FIRST) && answer_is("the count of bytes at LINE_OK", (int)input.total, (int)sizeof(FIRST));
    line_free(&reader);
    if (ok && reader.line.p)
        printf("    line_free keeps the line\n");
    return ok && !reader.line.p;
}

static int three_writes(void)
{
    Blob line = {NULL, 0}, part[3] = {{NULL, 0}, {NULL, 0}, {NULL, 0}};
    size_t third;
    need(call_line(&line, "1", &coded[OF_STATEMENT], &coded[OF_PROOF]), "line");
    third = line.n/3;
    need(blob_add(part, line.p, third) && blob_add(part + 1, line.p + third, third)
         && blob_add(part + 2, line.p + 2*third, line.n - 2*third) && text_add(part + 2, "\n"), "parts");
    feed(part, 3, 0);
    return line_is(LINE_OK, line.p, line.n) && line_is(LINE_END, NULL, 0);
}

/* One line of n bytes at the cap, then a good line, or no LF and the end. */
static int at_the_cap(size_t n, int ended, LineCode want)
{
    Blob part = {NULL, 0};
    size_t i;
    need(blob_fill(&part, 'a', n), "line");
    for (i = 0; i < n; ++i)
        part.p[i] = (unsigned char)('a' + i % 23);
    need(!ended || text_add(&part, "\n" SECOND "\n"), "line");
    feed(&part, 1, 0);
    return line_is(want, part.p, n) && (!ended || text_is(SECOND)) && line_is(LINE_END, NULL, 0);
}

static int cap_good(void) { return at_the_cap(CAP, 1, LINE_OK); }
static int cap_over(void) { return at_the_cap((size_t)CAP + 1, 1, LINE_LONG); }
static int cap_over_end(void) { return at_the_cap((size_t)CAP + 1, 0, LINE_LONG); }

static int endless_zero(void)
{
    int fd = open("/dev/zero", O_RDONLY);
    need(fd > 2 && dup2(fd, 0) == 0 && !close(fd), "/dev/zero");
    reader_start();
    input.stop_at = CAP;
    return line_is(LINE_STOP, NULL, 0);
}

static int endless_writer(void)
{
    Blob part = {NULL, 0};
    need(blob_fill(&part, 'a', BLOCK), "line");
    feed(&part, 1, 1);
    input.stop_at = CAP;
    return line_is(LINE_STOP, NULL, 0);
}

static int plain_check(const void *row)
{
    return ((const PlainRow *)row)->run();
}

static const PlainRow plain[] = {
    {"X17 1000000 different names", many_names}, {"X18 4000000 open arrays", open_arrays},
    {"X45 a complete call with escapes", escaped_call},
    {"X31 two lines in one write", two_lines}, {"X32 (a) one byte for each read", byte_by_byte},
    {"X32 (b) three writes with a pause", three_writes},
    {"X33 9747664 bytes", cap_good}, {"X33 9747665 bytes", cap_over}, {"X33 9747665 bytes with no LF", cap_over_end},
    {"X44 /dev/zero", endless_zero}, {"X44 a writer that never stops", endless_writer}
};

/* The part below starts the built langc. Each start has its own empty record directory. */
static char langc[S12_PATH], workspace[S12_PATH], record_dir[S12_PATH];
static int home = -1;
static Blob usage_text;
static const Blob nothing;

typedef struct { const char *name, *in, *want; } TalkRow;
typedef struct { const char *name, *word[4]; } UsageRow;
typedef struct { int in, out; pid_t pid; } Talk;

static void show(const char *label, const Blob *b, size_t at)
{
    size_t i;
    printf("      %s ", label);
    for (i = at; i < b->n && i - at < SHOWN; ++i)
        if (b->p[i] >= ' ' && b->p[i] < 127)
            putchar(b->p[i]);
        else
            printf("\\x%02x", b->p[i]);
    printf("%s\n", i < b->n ? "..." : "");
}

/* Show the two texts from the first place where they differ. */
static int bytes_are(const char *what, const Blob *got, const Blob *want)
{
    size_t at = 0;
    if (blob_same(got, want))
        return 1;
    while (at < got->n && at < want->n && got->p[at] == want->p[at])
        ++at;
    printf("    %s has %lu bytes, want %lu. Byte %lu differs\n", what, (unsigned long)got->n, (unsigned long)want->n,
           (unsigned long)at);
    show("got ", got, at);
    show("want", want, at);
    return 0;
}

static void record_make(void)
{
    char name[32];
    snprintf(name, sizeof(name), "record%u", checks);
    need(path_join(record_dir, sizeof(record_dir), workspace, name)
         && (!mkdir(record_dir, 0700) || setup_fault("cannot make", name)), "record directory");
}

/* The files that the record directory has at the end of a check. */
static struct {
    char name[RECORDS][65];
    DirFile file[RECORDS];
    unsigned count;
    int absent;
} kept;

static void hex_text(const unsigned char p[32], char out[65])
{
    int i;
    for (i = 0; i < 32; ++i)
        snprintf(out + 2*i, 3, "%02x", p[i]);
}

/* RECORD must stay until the end of the check. */
static void keep(const Blob *statement, const Blob *record)
{
    DirFile *f = &kept.file[kept.count];
    need(kept.count < RECORDS || setup_fault("too many", "records"), "keep");
    hex_text(statement->p + RUN_AT, kept.name[kept.count]);
    f->name = kept.name[kept.count++];
    f->bytes = record;
    f->mode = 0600;
}

static int record_is_kept(void)
{
    char why[256] = "the command made it";
    unsigned i;
    int dir, ok = kept.absent ? path_absent(record_dir) : dir_same(record_dir, kept.file, kept.count, why, sizeof(why));
    if (!ok)
        printf("    the record directory is wrong: %s\n", why);
    if (!ok || kept.absent)
        return ok;
    dir = open(record_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    for (i = 0; ok && i < kept.count; ++i)
        ok = entry_remove(dir, kept.file[i].name);
    need(ok && !close(dir) && !rmdir(record_dir), "record directory");
    return 1;
}

/* Each difference is printed, not only the first. */
static int command_is(char **argv, const Blob *in, int code, const Blob *out, const Blob *err)
{
    Outcome r;
    int ok;
    record_make();
    need(file_make(home, "in", in, 0600) && command_run(home, argv, "in", "langc", REPLY_MS, &r)
         && entry_remove(home, "in"), "langc");
    if (r.late || r.signal)
        printf("    %s %d\n", r.late ? "the time limit in ms passed:" : "signal", r.late ? REPLY_MS : r.signal);
    ok = answer_is("the exit of langc", r.code, code);
    ok = bytes_are("stdout", &r.out, out) && ok;
    ok = bytes_are("stderr", &r.err, err) && ok;
    outcome_free(&r);
    return record_is_kept() && ok;
}

static int server_is(const Blob *in, const Blob *want)
{
    char *argv[] = {langc, "--record", record_dir, "mcp", NULL};
    return command_is(argv, in, 0, want, &nothing);
}

static int usage_check(const void *row)
{
    const UsageRow *u = row;
    char *argv[6] = {langc};
    unsigned i;
    for (i = 0; i < 4 && u->word[i]; ++i)
        argv[i + 1] = (char *)u->word[i];
    return command_is(argv, &nothing, 2, &nothing, &usage_text);
}

static int talk_check(const void *row)
{
    const TalkRow *t = row;
    Blob in = {NULL, 0}, want = {NULL, 0};
    need(text_add(&in, t->in) && text_add(&want, t->want), "line");
    return server_is(&in, &want);
}

/* The token is an id, and in the second line also the version. */
static int echo_check(const void *row)
{
    const TokenRow *t = row;
    Blob in = {NULL, 0}, want = {NULL, 0};
    need(text_add(&in, REQUEST("@", "tools/list") "\n" WITH_META("@", "tools/list", OF_VERSION("@")) "\n")
         && text_add(&want, LIST("@")) && text_add(&want, t->token[0] == '"' ? VER("@", "@") : BAD_PARAMS("@"))
         && replace(&in, "@", t->token) == 3 && replace(&want, "@", t->token), "line");
    return server_is(&in, &want);
}

static int broken_check(const void *row)
{
    const CheckRow *c = row;
    Blob in = {NULL, 0}, want = {NULL, 0};
    need(blob_add(&in, c->text, c->n) && text_add(&in, "\n") && text_add(&want, NO_JSON), "line");
    return server_is(&in, &want);
}

static int levels_check(const void *row)
{
    const DepthRow *d = row;
    Blob in = {NULL, 0}, want = {NULL, 0};
    depth_line(&in, d->levels);
    need(text_add(&in, "\n") && text_add(&want, d->want == JSON_OK ? LIST("18") : NO_JSON), "line");
    return server_is(&in, &want);
}

static int talk_names(void)
{
    Blob in = {NULL, 0}, want = {NULL, 0};
    names_line(&in);
    need(text_add(&in, "\n") && text_add(&want, LIST("17")), "line");
    return server_is(&in, &want);
}

static int talk_arrays(void)
{
    Blob in = {NULL, 0}, want = {NULL, 0};
    need(blob_fill(&in, '[', OPEN_ARRAYS) && text_add(&in, "\n") && text_add(&want, NO_JSON), "line");
    return server_is(&in, &want);
}

/* A request with an id of N characters, and its reply. The id gets a NUL, because
   `replace` takes a text. */
static void long_id(size_t n, Blob *in, Blob *want)
{
    Blob id = {NULL, 0};
    need(text_add(&id, "\"") && blob_fill(&id, 'i', n) && blob_add(&id, "\"", 2)
         && text_add(in, REQUEST("@", "tools/list") "\n") && text_add(want, LIST("@"))
         && replace(in, "@", (const char *)id.p) == 1 && replace(want, "@", (const char *)id.p) == 1, "line");
    blob_free(&id);
}

static int talk_long_id(void)
{
    Blob in = {NULL, 0}, want = {NULL, 0};
    long_id(LONG_ID, &in, &want);
    return server_is(&in, &want);
}

/* X33. The blanks after the request are a part of its line of N bytes. */
static int long_line(size_t n, const char *end, const char *replies)
{
    Blob in = {NULL, 0}, want = {NULL, 0};
    need(text_add(&in, REQUEST("33", "tools/list")) && blob_fill(&in, ' ', n - in.n) && text_add(&in, end)
         && text_add(&want, replies), "line");
    return server_is(&in, &want);
}

static int talk_at_cap(void)
{
    return long_line(CAP, "\n", LIST("33"));
}

static int talk_over_cap(void)
{
    return long_line(CAP + 1, "\n" REQUEST("34", "tools/list") "\n", NO_REQUEST LIST("34"));
}

static int talk_over_cap_no_lf(void)
{
    return long_line(CAP + 1, "", NO_REQUEST);
}

/* The server gives the name and the version of the program. */
static int talk_version(void)
{
    char *argv[] = {langc, "--version", NULL};
    Blob want = {NULL, 0};
    need(text_add(&want, SERVER_NAME " " SERVER_VERSION " (S0 stub)\n"), "reply");
    return command_is(argv, &nothing, 0, &want, &nothing);
}

static void run_langc(char **argv)
{
    char *env[] = {NULL};
    execve(langc, argv, env);
}

/* The buffer keeps a reply until the fflush. There is no flush at the exit, so a
   reply that the command did not flush is lost. */
static void kiln_inside(int argc, char **argv)
{
    static char buffer[BLOCK];
    int code;
    if (hook.prepare)
        hook.prepare();
    setvbuf(stdout, buffer, _IOFBF, sizeof(buffer));
    code = kiln_main(argc, argv);
    if (hook.before_exit)
        hook.before_exit();
    _exit(code);
}

static void run_inside(char **argv)
{
    kiln_inside(4, argv);
}

/* The alarm stays after execve, so the server always ends. A message on stderr is a
   wrong reply. */
static void talk_open(Talk *t, void (*server)(char **argv))
{
    char *argv[] = {langc, "--record", record_dir, "mcp", NULL};
    int in[2], out[2];
    if (!record_dir[0]) /* a check can make it before the start */
        record_make();
    need(!pipe(in) && !pipe(out), "pipe");
    t->pid = fork();
    need(t->pid >= 0, "langc");
    if (!t->pid) {
        alarm(REPLY_MS/1000);
        signal(SIGPIPE, SIG_DFL);
        if (dup2(in[0], 0) == 0 && dup2(out[1], 1) == 1 && dup2(1, 2) == 2
            && !close(in[0]) && !close(in[1]) && !close(out[0]) && !close(out[1]))
            server(argv);
        _exit(127);
    }
    signal(SIGPIPE, SIG_IGN);
    need(!close(in[0]) && !close(out[1]), "pipe");
    t->in = in[1];
    t->out = out[0];
}

static void talk_start(Talk *t)
{
    talk_open(t, run_langc);
}

/* The command runs in the process of the test, with its hooks. */
static void talk_inside_of(Talk *t, void (*server)(char **argv))
{
    need(!pipe(ready), "pipe");
    talk_open(t, server);
    need(!close(ready[1]), "pipe");
}

static void talk_inside(Talk *t)
{
    talk_inside_of(t, run_inside);
}

static int talk_send(const Talk *t, const char *text, size_t n)
{
    int ok = write(t->in, text, n) == (ssize_t)n;
    if (!ok)
        printf("    langc closed its input\n");
    return ok;
}

/* Read to the LF, to the end of the output or to the time limit. */
static void talk_read(const Talk *t, long limit_ms, Blob *got)
{
    struct timespec from;
    long left = limit_ms;
    ssize_t k = 1;
    clock_gettime(CLOCK_MONOTONIC, &from);
    while (k > 0 && left > 0 && !(got->n && got->p[got->n - 1] == '\n')) {
        struct pollfd one = {t->out, POLLIN, 0};
        char block[BLOCK];
        k = poll(&one, 1, (int)left);
        k = k > 0 ? read(t->out, block, sizeof(block)) : k;
        need(k <= 0 || blob_add(got, block, (size_t)k), "reply");
        left = limit_ms - elapsed_ms(&from);
    }
}

static int talk_gets(const Talk *t, const char *what, long limit_ms, const char *text)
{
    Blob got = {NULL, 0}, want = {NULL, 0};
    need(text_add(&want, text), "reply");
    talk_read(t, limit_ms, &got);
    return bytes_are(what, &got, &want);
}

/* The code is -1 for an end by a signal, and the signal is 0 for an exit. */
static int ended_is(const Talk *t, int code, int number)
{
    int status = 0, ok;
    need(waitpid(t->pid, &status, 0) == t->pid, "langc");
    ok = answer_is("the signal of langc", WIFSIGNALED(status) ? WTERMSIG(status) : 0, number);
    return answer_is("the exit of langc", WIFEXITED(status) ? WEXITSTATUS(status) : -1, code) && ok;
}

static int exit_is(const Talk *t, int code, int number)
{
    int ok = ended_is(t, code, number);
    return record_is_kept() && ok;
}

/* The server ends with no more output. Its input can still be open. */
static int talk_closes(const Talk *t, int code)
{
    int ok = talk_gets(t, "the output after the last reply", REPLY_MS, "");
    need(!close(t->out), "pipe");
    return ended_is(t, code, 0) && ok;
}

static int talk_ends(const Talk *t, int code)
{
    int ok = talk_closes(t, code);
    return record_is_kept() && ok;
}

static int talk_end(const Talk *t)
{
    need(!close(t->in), "pipe");
    return talk_ends(t, 0);
}

static const char turn_one[] = REQUEST("1", "tools/list") "\n", turn_two[] = REQUEST("2", "tools/list") "\n";

static int two_turns(const Talk *t)
{
    int ok = talk_send(t, turn_one, sizeof(turn_one) - 1) && talk_gets(t, "the first reply", REPLY_MS, LIST("1"))
        && talk_send(t, turn_two, sizeof(turn_two) - 1) && talk_gets(t, "the second reply", REPLY_MS, LIST("2"));
    return talk_end(t) && ok;
}

static int talk_in_turns(void)
{
    Talk t;
    talk_start(&t);
    return two_turns(&t);
}

static int talk_one_byte(void)
{
    const struct timespec pause = {0, 1000000};
    size_t i, end = sizeof(turn_one) - 2; /* the place of the LF */
    Talk t;
    int ok = 1;
    talk_start(&t);
    for (i = 0; ok && i < end; ++i) {
        ok = talk_send(&t, turn_one + i, 1);
        nanosleep(&pause, NULL);
    }
    ok = ok && talk_gets(&t, "the output before the LF", QUIET_MS, "") && talk_send(&t, turn_one + end, 1)
        && talk_gets(&t, "the reply", REPLY_MS, LIST("1"));
    return talk_end(&t) && ok;
}

/* The rows with a hook. The alarm of the server is their time limit. */
static int send_one(const Talk *t)
{
    return talk_send(t, turn_one, sizeof(turn_one) - 1);
}

static int one_reply(const Talk *t)
{
    return talk_gets(t, "the reply", REPLY_MS, LIST("1"));
}

/* The command is at the hook, and SIGINT is blocked there. */
static int at_hook(void)
{
    struct pollfd one = {ready[0], POLLIN, 0};
    char got = '-';
    int ok = poll(&one, 1, REPLY_MS) == 1 && read(ready[0], &got, 1) == 1 && got == 'b';
    if (!ok)
        printf("    the command %s\n", got == 'o' ? "has SIGINT open at the hook" : "did not come to the hook");
    return ok;
}

static void interrupt(const Talk *t, int times)
{
    while (times--)
        need(!kill(t->pid, SIGINT), "interrupt");
}

/* X19 (a). The next request is good. */
static int memory_fault(const char *function)
{
    Talk t;
    int ok;
    hook.no_memory_in = function;
    talk_inside(&t);
    ok = send_one(&t) && talk_gets(&t, "the reply to the fault", REPLY_MS, NO_MEMORY)
        && talk_send(&t, turn_two, sizeof(turn_two) - 1) && talk_gets(&t, "the next reply", REPLY_MS, LIST("2"));
    return talk_end(&t) && ok;
}

static int no_line_memory(void)
{
    return memory_fault("line_add");
}

static int no_name_memory(void)
{
    return memory_fault("name_add");
}

/* X20. The input stays open, so only the write fault can end the server. */
static void close_output(void)
{
    close(1);
}

static int closed_output(void)
{
    Talk t;
    int ok;
    hook.prepare = close_output;
    talk_inside(&t);
    ok = send_one(&t);
    return talk_ends(&t, 2) && ok;
}

static void ignore_pipe(void)
{
    signal(SIGPIPE, SIG_IGN);
}

static int no_reader(const Talk *t, int code, int number)
{
    int ok;
    need(!close(t->out), "pipe");
    ok = send_one(t);
    return exit_is(t, code, number) && ok;
}

static int no_reader_ignored(void)
{
    Talk t;
    hook.prepare = ignore_pipe;
    talk_inside(&t);
    return no_reader(&t, 2, 0);
}

static int no_reader_default(void)
{
    Talk t;
    talk_start(&t);
    return no_reader(&t, -1, SIGPIPE);
}

/* X23 */
static int interrupt_idle(void)
{
    Talk t;
    int ok;
    hook.before_wait = tell;
    talk_inside(&t);
    ok = at_hook();
    interrupt(&t, 1);
    return talk_ends(&t, 130) && ok;
}

/* X23. The second SIGINT comes when file_end has put the old action back. That action ends
   the process, so SIGINT must stay blocked. */
static int interrupt_two_times(void)
{
    Talk t;
    int ok;
    hook.before_exit = interrupt_self;
    talk_inside(&t);
    ok = send_one(&t) && one_reply(&t);
    interrupt(&t, 1);
    return talk_ends(&t, 130) && ok;
}

/* X23. The action of SIGINT from before the command is there again after it, or the exit
   is 3. A second file_begin would lose that action. */
static void mark_action(void)
{
    signal(SIGINT, on_interrupt);
}

static void compare_action(void)
{
    struct sigaction now;
    if (sigaction(SIGINT, NULL, &now) || now.sa_handler != on_interrupt)
        _exit(3);
}

static int action_returns(void)
{
    Talk t;
    hook.prepare = mark_action;
    hook.before_exit = compare_action;
    talk_inside(&t);
    return two_turns(&t);
}

/* X26 */
static int interrupt_before_wait(void)
{
    Talk t;
    hook.before_wait = interrupt_self;
    talk_inside(&t);
    return talk_ends(&t, 130);
}

/* X27 */
static void block_interrupt(void)
{
    sigset_t one;
    sigemptyset(&one);
    sigaddset(&one, SIGINT);
    sigprocmask(SIG_BLOCK, &one, NULL);
}

static int interrupt_blocked(void)
{
    Talk t;
    int ok;
    hook.prepare = block_interrupt;
    hook.before_wait = tell;
    talk_inside(&t);
    ok = at_hook();
    interrupt(&t, 1);
    ok = send_one(&t) && one_reply(&t) && ok;
    return talk_end(&t) && ok;
}

/* X42 (a) */
static int interrupt_flush(void)
{
    Talk t;
    int ok;
    hook.before_flush = tell_and_interrupt;
    talk_inside(&t);
    ok = send_one(&t) && at_hook() && one_reply(&t);
    return talk_ends(&t, 130) && ok;
}

/* X42 (b). The pipe is full of points, so the server waits in its flush when SIGINT comes. */
static void fill_output(void)
{
    int flags = fcntl(1, F_GETFL);
    if (flags < 0 || fcntl(1, F_SETFL, flags | O_NONBLOCK))
        _exit(127);
    while (write(1, ".", 1) == 1) {}
    if (fcntl(1, F_SETFL, flags))
        _exit(127);
}

static int interrupt_full_pipe(void)
{
    Blob got = {NULL, 0}, want = {NULL, 0}, reply;
    size_t points = 0;
    Talk t;
    int ok;
    hook.prepare = fill_output;
    hook.before_flush = tell;
    talk_inside(&t);
    ok = send_one(&t) && at_hook();
    interrupt(&t, 5);
    talk_read(&t, REPLY_MS, &got);
    while (points < got.n && got.p[points] == '.')
        ++points;
    reply.p = got.p + points;
    reply.n = got.n - points;
    need(text_add(&want, LIST("1")), "reply");
    ok = bytes_are("the reply", &reply, &want) && ok;
    return talk_ends(&t, 130) && ok;
}

/* X42 (c). The reply does not fit in the pipe, so the server waits in its write when SIGINT comes. */
static int interrupt_long_reply(void)
{
    Blob in = {NULL, 0}, got = {NULL, 0}, want = {NULL, 0};
    struct pollfd one = {-1, POLLIN, 0};
    Talk t;
    int ok;
    long_id(PIPE_ID, &in, &want);
    talk_inside(&t);
    one.fd = t.out;
    ok = talk_send(&t, (const char *)in.p, in.n) && poll(&one, 1, REPLY_MS) == 1;
    interrupt(&t, 5);
    talk_read(&t, REPLY_MS, &got);
    ok = bytes_are("the reply", &got, &want) && ok;
    return talk_ends(&t, 130) && ok;
}

/* X43. The input stays open, so an exit is not the end of the input. */
static int read_fault(void)
{
    Talk t;
    int ok;
    hook.no_read_at = 2;
    talk_inside(&t);
    ok = send_one(&t) && one_reply(&t) && talk_send(&t, "x", 1);
    return talk_ends(&t, 2) && ok;
}

static int wait_fault(void)
{
    Talk t;
    hook.no_wait = 1;
    talk_inside(&t);
    return talk_ends(&t, 2);
}

static int input_fault(void (*prepare)(void))
{
    Talk t;
    hook.prepare = prepare;
    talk_inside(&t);
    return talk_ends(&t, 2);
}

static void close_input(void)
{
    close(0);
}

static void input_from(const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0 || dup2(fd, 0) || close(fd))
        _exit(127);
}

static void read_directory(void)
{
    input_from(".");
}

static int closed_input(void)
{
    return input_fault(close_input);
}

static int directory_input(void)
{
    return input_fault(read_directory);
}

/* X44. SIGINT comes from the read after the cap. */
static void read_zeros(void)
{
    input_from("/dev/zero");
}

static int interrupt_zeros(void)
{
    Talk t;
    hook.prepare = read_zeros;
    input.stop_at = CAP;
    talk_inside(&t);
    return talk_ends(&t, 130);
}

static int interrupt_writer(void)
{
    static char block[BLOCK];
    Talk t;
    memset(block, 'a', sizeof(block));
    input.stop_at = CAP;
    talk_inside(&t);
    while (write(t.in, block, sizeof(block)) > 0) {}
    return talk_ends(&t, 130);
}

/* M11: no server without a record directory. X39: no loose parse of the words. */
static const UsageRow usages[] = {
    {"M11 mcp", {"mcp"}}, {"X39 --record DIR mcp x", {"--record", record_dir, "mcp", "x"}},
    {"X39 --record DIR", {"--record", record_dir}}, {"X39 --record \"\" mcp", {"--record", "", "mcp"}}
};

#define TWO_PROOFS "{\"statement\":\"AAAA\",\"proof\":\"AAAA\",\"proof\":\"AAAA\"}"
#define GOOD_PARAMS "\"params\":{\"_meta\":{" MCP_META "}}}\n"
/* The older form starts here. */
#define START INIT("0", "2025-11-25") "\n"
#define START_REPLY STARTED("0", "2025-11-25")
#define OF_2025 "\"protocolVersion\":\"2025-11-25\","
/* The call has no version, and the wrong `initialize` does not select the older form. */
#define NO_START(name, fields) {"X08 initialize " name, INIT_OF("0", fields) "\n" OLD_CALL("8") "\n", \
    BAD_PARAMS("0") BAD_PARAMS("8")}
static const TalkRow talks[] = {
    {"M09 a third argument",
     CALLING("1", "tools/call", META, "verify", "{\"statement\":\"AAAA\",\"proof\":\"AAAA\",\"path\":\"a\"}") "\n", BAD("1")},
    {"M09 no proof", CALLING("1", "tools/call", META, "verify", "{\"statement\":\"AAAA\"}") "\n", BAD("1")},
    {"M09 the proof is a number",
     CALLING("1", "tools/call", META, "verify", "{\"statement\":\"AAAA\",\"proof\":7}") "\n", BAD("1")},
    {"M10 version 1999-01-01", CALL_OF("\"1999-01-01\"") "\n", VER("1", "\"1999-01-01\"")},
    {"M10 version 2025-11-25", CALL_OF("\"2025-11-25\"") "\n", VER("1", "\"2025-11-25\"")},
    {"M10 version 2025-06-18", CALL_OF("\"2025-06-18\"") "\n", VER("1", "\"2025-06-18\"")},
    {"M10 no _meta", CALLING("1", "tools/call", "", "verify", STRINGS) "\n", BAD_PARAMS("1")},
    {"M13 {", "{\n", NO_JSON},
    {"M14 tools/none", CALLING("14", "tools/none", META, "verify", STRINGS) "\n", NO_METHOD("14")},
    {"M14 tools/none with an unknown tool", CALLING("14", "tools/none", META, "verify2", STRINGS) "\n", NO_METHOD("14")},
    {"M16 the tool verify2", CALLING("16", "tools/call", META, "verify2", STRINGS) "\n", BAD_PARAMS("16")},
    {"M17 an array with a call", "[" GOOD("17") "]\n", NO_REQUEST},
    {"M18 a wrong version before the method and the capabilities",
     WITH_META("18", "tools/none", "{\"" VERSION "\":\"1999-01-01\"}") "\n", VER("18", "\"1999-01-01\"")},
    {"M20 {}", "{}\n", NO_REQUEST},
    {"M24 id null", GOOD("null") "\n", NO_REQUEST}, {"M25 id [25]", GOOD("[25]") "\n", NO_REQUEST},
    {"X02 ping", REQUEST("2", "ping") "\n", NO_METHOD("2")},
    {"X02 ping with no params", "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"ping\"}\n", BAD_PARAMS("2")},
    {"X05 no version", WITH_META("5", "tools/list", "{\"" CAPABLE "\":{}}") "\n", BAD_PARAMS("5")},
    {"X05 version 7", WITH_META("5", "tools/list", OF_VERSION("7")) "\n", BAD_PARAMS("5")},
    {"X05 no capabilities", WITH_META("5", "tools/list", "{\"" VERSION "\":\"2026-07-28\"}") "\n", BAD_PARAMS("5")},
    {"X05 capabilities []",
     WITH_META("5", "tools/list", "{\"" VERSION "\":\"2026-07-28\",\"" CAPABLE "\":[]}") "\n", BAD_PARAMS("5")},
    {"X06 params {}", PARAMS("6", "tools/list", "{}") "\n", BAD_PARAMS("6")},
    {"X06 _meta []", WITH_META("6", "tools/list", "[]") "\n", BAD_PARAMS("6")},
    {"X15 the method tools/list\\u0000", REQUEST("15", "tools/list\\u0000") "\n", NO_METHOD("15")},
    {"X15 the tool verify\\u0000", CALLING("15", "tools/call", META, "verify\\u0000", STRINGS) "\n", BAD_PARAMS("15")},
    /* Each request is good but for its equal names. */
    {"X16 two id", META_OPEN("1", "tools/list") "}},\"id\":2}\n", NO_REQUEST},
    {"X16 id and \\u0069d", META_OPEN("1", "tools/list") "}},\"\\u0069d\":2}\n", NO_REQUEST},
    {"X16 two proof", CALLING("1", "tools/call", META, "verify", TWO_PROOFS) "\n", NO_REQUEST},
    {"X16 equal names deep in _meta",
     META_OPEN("1", "tools/list") ",\"a\":{\"b\":[{\"c\":0,\"c\":1}]}}}}\n", NO_REQUEST},
    {"X16 the same name in different objects",
     META_OPEN("16", "tools/list") ",\"id\":1,\"a\":{\"id\":1}}}}\n", LIST("16")},
    {"X21 no input", "", ""}, {"X21 a line with no LF", REQUEST("21", "tools/list"), LIST("21")},
    {"X21 an empty line", "\n" REQUEST("21", "tools/list") "\n", NO_JSON LIST("21")},
    {"X21 CR LF", REQUEST("21", "tools/list") "\r\n", LIST("21")},
    {"X31 two lines in one write", REQUEST("1", "tools/list") "\n" REQUEST("2", "tools/list") "\n", LIST("1") LIST("2")},
    {"X35 jsonrpc 1.0", "{\"jsonrpc\":\"1.0\",\"id\":35,\"method\":\"tools/list\"," GOOD_PARAMS, NO_REQUEST},
    {"X35 no jsonrpc", "{\"id\":35,\"method\":\"tools/list\"," GOOD_PARAMS, NO_REQUEST},
    {"X35 no method", "{\"jsonrpc\":\"2.0\",\"id\":35," GOOD_PARAMS, NO_REQUEST},
    {"X35 the method 7", "{\"jsonrpc\":\"2.0\",\"id\":35,\"method\":7," GOOD_PARAMS, NO_REQUEST},
    {"X35 a reply", "{\"jsonrpc\":\"2.0\",\"id\":35,\"result\":{}}\n", NO_REQUEST},
    {"X41 params 7", PARAMS("41", "tools/call", "7") "\n", NO_REQUEST},
    {"X41 params \"x\"", PARAMS("41", "tools/call", "\"x\"") "\n", NO_REQUEST},
    {"X41 params true", PARAMS("41", "tools/call", "true") "\n", NO_REQUEST},
    {"X41 params false", PARAMS("41", "tools/call", "false") "\n", NO_REQUEST},
    {"X41 params null", PARAMS("41", "tools/call", "null") "\n", NO_REQUEST},
    {"X41 params 7 with no id", "{\"jsonrpc\":\"2.0\",\"method\":\"tools/list\",\"params\":7}\n", NO_REQUEST},
    {"X01 ping after initialize", START NO_PARAMS("1", "ping") "\n", START_REPLY REPLY("1", "\"result\":{}")},
    {"X03 no arguments", PARAMS("3", "tools/call", "{" META "\"name\":\"verify\"}") "\n", BAD("3")},
    {"X03 arguments {}", CALLING("3", "tools/call", META, "verify", "{}") "\n", BAD("3")},
    {"X03 no arguments in the older form", START PARAMS("3", "tools/call", "{\"name\":\"verify\"}") "\n",
     START_REPLY OLD_BAD("3")},
    {"X03 arguments {} in the older form", START CALLING("3", "tools/call", "", "verify", "{}") "\n",
     START_REPLY OLD_BAD("3")},
    {"X04 initialize with 2025-06-18", INIT("4", "2025-06-18") "\n", STARTED("4", "2025-06-18")},
    {"X04 initialize with 2025-11-25", INIT("4", "2025-11-25") "\n", STARTED("4", "2025-11-25")},
    {"X04 initialize with 2024-11-05", INIT("4", "2024-11-05") "\n", STARTED("4", "2025-11-25")},
    {"X04 initialize with 2026-07-28", INIT("4", "2026-07-28") "\n", STARTED("4", "2025-11-25")},
    {"X04 initialize with x", INIT("4", "x") "\n", STARTED("4", "2025-11-25")},
    {"X07 five wrong params", FIVE(META), FIVE_BAD},
    {"X07 five wrong params in the older form", START FIVE(""), START_REPLY FIVE_BAD},
    NO_START("with no version", "\"capabilities\":{}," CLIENT),
    NO_START("with version 7", "\"protocolVersion\":7,\"capabilities\":{}," CLIENT),
    NO_START("with no capabilities", OF_2025 CLIENT),
    NO_START("with capabilities []", OF_2025 "\"capabilities\":[]," CLIENT),
    NO_START("with no clientInfo", OF_2025 "\"capabilities\":{}"),
    NO_START("with clientInfo \"t\"", OF_2025 "\"capabilities\":{},\"clientInfo\":\"t\""),
    {"X10 initialize with no id",
     "{\"jsonrpc\":\"2.0\",\"method\":\"initialize\",\"params\":{" OF_2025 "\"capabilities\":{}," CLIENT "}}\n"
     OLD_CALL("10") "\n", BAD_PARAMS("10")},
    {"X11 server/discover", REQUEST("11", "server/discover") "\n", DISCOVERED("11")},
    {"X11 tools/list", REQUEST("11", "tools/list") "\n", LIST("11")},
    {"X11 tools/list in the older form", START NO_PARAMS("11", "tools/list") "\n", START_REPLY OLD_LIST("11")},
    {"X29 server/discover after initialize", START REQUEST("29", "server/discover") "\n", START_REPLY NO_METHOD("29")},
    {"X36 a cursor", PARAMS("36", "tools/list", "{" META "\"cursor\":\"x\"}") "\n", BAD_PARAMS("36")},
    {"X36 a cursor in the older form", START PARAMS("36", "tools/list", "{\"cursor\":\"x\"}") "\n",
     START_REPLY BAD_PARAMS("36")}
};

static int plan_refused(void); /* with the verdicts */

static const PlainRow talk_plain[] = {
    {"X17 1000000 different names", talk_names}, {"X18 4000000 open arrays", talk_arrays},
    {"X46 an id of 5000000 characters", talk_long_id}, {"X32 (a) one byte for each write", talk_one_byte},
    {"X34 the next request after the reply", talk_in_turns},
    {"X11 the name and the version of --version", talk_version}, {"X20 SIGPIPE", no_reader_default},
    {"X33 a line of 9747664 bytes", talk_at_cap}, {"X33 a line of 9747665 bytes", talk_over_cap},
    {"X33 9747665 bytes with no LF", talk_over_cap_no_lf},
    {"M03 SESSION_PLAN with a detail, also from the command line", plan_refused}
};

static Blob record_a, record_b, record_other; /* the records of A, of B and of `other` */
static Blob statement_b, proof_b, other, proof_other, bad_proof, ones_proof, marks;
static char statement_path[S12_PATH], proof_path[S12_PATH];

#define INITIALIZED "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}\n"
#define CANCELLED "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/cancelled\",\"params\":{\"requestId\":1}}\n"

/* The objects come from docs/SESSION.md and the fixtures, never from reply_text. */
static void accepted_object(Blob *out, const Blob *statement, unsigned links)
{
    char run[65], session[65], text[320];
    unsigned char digest[32];
    int n;
    digest_of(statement->p, statement->n, digest);
    hex_text(digest, session);
    hex_text(statement->p + RUN_AT, run);
    n = snprintf(text, sizeof(text), "{\"schema\":\"kiln-verify-v1\",\"result\":\"Accepted\",\"run\":\"%s\","
                 "\"session\":\"%s\",\"record\":\"FirstUse\",\"links\":%u}", run, session, links);
    need(n > 0 && (size_t)n < sizeof(text) && text_add(out, text), "object");
}

static void refused_object(Blob *out, const char *code, const char *detail)
{
    need(refusal_line(out, code, detail), "object");
    --out->n; /* the LF */
}

static void verdict_add(Blob *out, int older, const char *id, const Blob *object, int refused)
{
    Blob text = {NULL, 0};
    need(blob_add(&text, object->p, object->n) && replace(&text, "\"", "\\\"")
         && text_add(out, "{\"jsonrpc\":\"2.0\",\"id\":") && text_add(out, id) && text_add(out, ",\"result\":{")
         && text_add(out, older ? "" : "\"resultType\":\"complete\",")
         && text_add(out, "\"content\":[{\"type\":\"text\",\"text\":\"") && blob_add(out, text.p, text.n)
         && text_add(out, "\"}],\"structuredContent\":") && blob_add(out, object->p, object->n)
         && text_add(out, refused ? ",\"isError\":true}}\n" : ",\"isError\":false}}\n"), "verdict");
    blob_free(&text);
}

/* Add one line with its LF, from the bytes of the two files. */
static void call_of(Blob *line, const char *id, const Blob *statement, const Blob *proof)
{
    Blob s = {NULL, 0}, p = {NULL, 0};
    need(base64_add(&s, statement) && base64_add(&p, proof) && call_line(line, id, &s, &p) && text_add(line, "\n"), "line");
    blob_free(&s);
    blob_free(&p);
}

/* A call with no `_meta`. */
static void old_call_of(Blob *line, const char *id)
{
    call_of(line, id, &file[OF_STATEMENT], &file[OF_PROOF]);
    need(replace(line, META, "") == 1 || setup_fault("cannot edit", "the call"), "line");
}

static int turn_is(const Talk *t, const Blob *in, const Blob *want)
{
    Blob got = {NULL, 0};
    int ok = talk_send(t, (const char *)in->p, in->n);
    talk_read(t, REPLY_MS, &got);
    ok = bytes_are("the reply", &got, want) && ok;
    blob_free(&got);
    return ok;
}

static int turn_gives(const Talk *t, const char *in, const char *want)
{
    return talk_send(t, in, strlen(in)) && talk_gets(t, "the reply", REPLY_MS, want);
}

static int accepts_line(const Talk *t, int older, const char *id, const Blob *line, const Blob *statement, unsigned links)
{
    Blob object = {NULL, 0}, want = {NULL, 0};
    accepted_object(&object, statement, links);
    verdict_add(&want, older, id, &object, 0);
    return turn_is(t, line, &want);
}

static int refuses_line(const Talk *t, int older, const char *id, const Blob *line, const char *code, const char *detail)
{
    Blob object = {NULL, 0}, want = {NULL, 0};
    refused_object(&object, code, detail);
    verdict_add(&want, older, id, &object, 1);
    return turn_is(t, line, &want);
}

static int accepts(const Talk *t, const char *id, const Blob *statement, const Blob *proof, unsigned links)
{
    Blob line = {NULL, 0};
    call_of(&line, id, statement, proof);
    return accepts_line(t, 0, id, &line, statement, links);
}

static int accepts_a(const Talk *t, const char *id)
{
    return accepts(t, id, &file[OF_STATEMENT], &file[OF_PROOF], 0);
}

static int refuses(const Talk *t, const char *id, const Blob *statement, const Blob *proof, const char *code, const char *detail)
{
    Blob line = {NULL, 0};
    int ok;
    call_of(&line, id, statement, proof);
    ok = refuses_line(t, 0, id, &line, code, detail);
    blob_free(&line);
    return ok;
}

static int replays_a(const Talk *t, const char *id)
{
    return refuses(t, id, &file[OF_STATEMENT], &file[OF_PROOF], "SESSION_REPLAY", NULL);
}

/* The two texts go into the line as they are. */
static int refuses_texts(const Talk *t, const char *id, const Blob *statement, const Blob *proof)
{
    Blob line = {NULL, 0};
    need(call_line(&line, id, statement, proof) && text_add(&line, "\n"), "line");
    return refuses_line(t, 0, id, &line, "SESSION_FORMAT", NULL);
}

static void keep_a(void)
{
    keep(&file[OF_STATEMENT], &record_a);
}

/* The record directory has the record of A before the start. */
static void start_with_a(void)
{
    int dir;
    record_make();
    keep_a();
    dir = open(record_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    need(dir >= 0 && file_make(dir, kept.file[0].name, &record_a, 0600) && !close(dir), "record directory");
}

static void longer(Blob *out, const Blob *from, size_t zeros)
{
    need(blob_add(out, from->p, from->n) && blob_fill(out, 0, zeros), "file");
}

/* M01 */
static int first_use(void)
{
    Talk t;
    int ok;
    keep_a();
    talk_inside(&t);
    ok = accepts_a(&t, "1");
    return talk_end(&t) && ok;
}

/* M02 */
static int replay_twice(void)
{
    Talk t;
    int ok;
    keep_a();
    talk_inside(&t);
    ok = accepts_a(&t, "1") && replays_a(&t, "2");
    need(!close(t.in), "pipe");
    ok = talk_closes(&t, 0) && ok;
    talk_inside(&t);
    ok = replays_a(&t, "2") && ok;
    return talk_end(&t) && ok;
}

/* M03 */
static int altered_proof(void)
{
    Talk t;
    int ok;
    talk_inside(&t);
    ok = refuses(&t, "3", &file[OF_STATEMENT], &bad_proof, "SESSION_PROOF", "AIR_CONSTRAINT");
    return talk_end(&t) && ok;
}

/* M04 */
static int two_links(void)
{
    Talk t;
    int ok;
    start_with_a();
    keep(&statement_b, &record_b);
    talk_inside(&t);
    ok = accepts(&t, "4", &statement_b, &proof_b, 2);
    return talk_end(&t) && ok;
}

/* M05 */
static int bad_base64(void (*start)(Talk *t))
{
    Talk t;
    int ok;
    start(&t);
    ok = refuses_texts(&t, "5", &marks, &coded[OF_PROOF]) && refuses_texts(&t, "5", &coded[OF_STATEMENT], &marks);
    return talk_end(&t) && ok;
}

static int bad_base64_inside(void) { return bad_base64(talk_inside); }
static int bad_base64_langc(void) { return bad_base64(talk_start); }

/* M06. The base64 of the proof comes before the length of the statement. */
static int bad_proof_text(void)
{
    Blob statement = {NULL, 0}, text = {NULL, 0};
    Talk t;
    int ok;
    longer(&statement, &file[OF_STATEMENT], 1);
    need(base64_add(&text, &statement), "base64");
    talk_inside(&t);
    ok = refuses_texts(&t, "6", &text, &marks);
    return talk_end(&t) && ok;
}

/* M07 */
static int refuses_longer(const Talk *t, const Blob *statement, const Blob *proof, size_t zeros, int of_proof)
{
    Blob more = {NULL, 0};
    int ok;
    longer(&more, of_proof ? proof : statement, zeros);
    ok = refuses(t, "7", of_proof ? statement : &more, of_proof ? &more : proof, "SESSION_LENGTH", NULL);
    blob_free(&more);
    return ok;
}

static int long_statement(void)
{
    const Blob *a = &file[OF_STATEMENT], *w = &file[OF_PROOF];
    Talk t;
    int ok;
    talk_inside(&t);
    ok = refuses_longer(&t, a, w, 33027, 0) && refuses_longer(&t, a, w, 33030, 0);
    return talk_end(&t) && ok;
}

/* M08. The line starts with a good call. Blanks go to OVER bytes after the cap, then comes END. */
static int long_call_of(size_t over, const char *end)
{
    Blob line = {NULL, 0}, want = {NULL, 0};
    Talk t;
    int ok;
    keep_a();
    call_of(&line, "8", &file[OF_STATEMENT], &file[OF_PROOF]);
    --line.n; /* the LF */
    need(blob_fill(&line, ' ', (size_t)CAP + over - line.n) && text_add(&line, end) && text_add(&want, NO_REQUEST), "line");
    talk_inside(&t);
    ok = turn_is(&t, &line, &want) && accepts_a(&t, "9");
    return talk_end(&t) && ok;
}

static int long_call(void) { return long_call_of(1, "\n"); }
/* The rest is longer than one block of the reader. The good request at its end gets no reply. */
static int long_rest(void) { return long_call_of(BLOCK + 1, turn_one); }

/* M12, and X09 with a second `initialize` */
static int older_call(int two)
{
    Blob line = {NULL, 0};
    Talk t;
    int ok;
    keep_a();
    old_call_of(&line, "1");
    talk_inside(&t);
    ok = (!two || turn_gives(&t, INIT("9", "2025-06-18") "\n", STARTED("9", "2025-06-18")))
        && turn_gives(&t, START, START_REPLY) && accepts_line(&t, 1, "1", &line, &file[OF_STATEMENT], 0);
    return talk_end(&t) && ok;
}

static int older_form(void) { return older_call(0); }
static int two_initialize(void) { return older_call(1); }

/* M15 and M21: a message with no reply, then a call. */
static int silent_then(const char *id, const Blob *first)
{
    Blob line = {NULL, 0};
    Talk t;
    int ok;
    keep_a();
    need(blob_add(&line, first->p, first->n), "line");
    call_of(&line, id, &file[OF_STATEMENT], &file[OF_PROOF]);
    talk_inside(&t);
    ok = accepts_line(&t, 0, id, &line, &file[OF_STATEMENT], 0);
    return talk_end(&t) && ok;
}

static int after_initialized(void)
{
    Blob first = {NULL, 0};
    need(text_add(&first, INITIALIZED), "line");
    return silent_then("15", &first);
}

static int call_no_id(void)
{
    Blob first = {NULL, 0};
    call_of(&first, "0", &file[OF_STATEMENT], &file[OF_PROOF]);
    need(replace(&first, "\"id\":0,", "") == 1 || setup_fault("cannot edit", "the call"), "line");
    return silent_then("21", &first);
}

/* M01 with its id after the two strings, which the server decodes in place. */
static int id_after_params(void)
{
    Blob line = {NULL, 0};
    Talk t;
    int ok;
    keep_a();
    call_of(&line, "77", &file[OF_STATEMENT], &file[OF_PROOF]);
    need((replace(&line, "\"id\":77,", "") == 1 && replace(&line, "}}}\n", "}},\"id\":77}\n") == 1)
         || setup_fault("cannot edit", "the call"), "line");
    talk_inside(&t);
    ok = accepts_line(&t, 0, "77", &line, &file[OF_STATEMENT], 0);
    return talk_end(&t) && ok;
}

/* X19 (b). The next call is good. */
static int check_fault(void)
{
    Blob line = {NULL, 0}, want = {NULL, 0};
    Talk t;
    int ok;
    keep_a();
    call_of(&line, "1", &file[OF_STATEMENT], &file[OF_PROOF]);
    need(text_add(&want, ERR("1", "-32603", "Internal error")), "reply");
    talk_inside(&t);
    ok = turn_is(&t, &line, &want) && accepts_a(&t, "2");
    return talk_end(&t) && ok;
}

static int no_work_memory(void)
{
    hook.no_work = 1;
    return check_fault();
}

static int no_shape_memory(void)
{
    hook.shape = AIR_MEMORY;
    return check_fault();
}

static int no_check_memory(void)
{
    hook.check = AIR_MEMORY;
    return check_fault();
}

/* X22 */
static int cancelled_call(void)
{
    Blob line = {NULL, 0};
    Talk t;
    int ok;
    keep_a();
    need(text_add(&line, CANCELLED), "line");
    call_of(&line, "2", &file[OF_STATEMENT], &file[OF_PROOF]);
    talk_inside(&t);
    ok = accepts_a(&t, "1") && refuses_line(&t, 0, "2", &line, "SESSION_REPLAY", NULL);
    return talk_end(&t) && ok;
}

/* X24 */
static int interrupt_after_call(void)
{
    Talk t;
    int ok;
    keep_a();
    talk_inside(&t);
    ok = accepts_a(&t, "1");
    interrupt(&t, 1);
    return talk_ends(&t, 130) && ok;
}

/* X25 */
static int interrupt_check(void)
{
    Blob line = {NULL, 0};
    Talk t;
    int ok;
    hook.in_check = interrupt_self;
    call_of(&line, "1", &file[OF_STATEMENT], &file[OF_PROOF]);
    talk_inside(&t);
    ok = talk_send(&t, (const char *)line.p, line.n);
    return talk_ends(&t, 130) && ok;
}

/* X28. The older form does not read `_meta`. */
static int older_with_meta(void)
{
    Blob line = {NULL, 0}, next = {NULL, 0};
    Talk t;
    int ok;
    keep_a();
    call_of(&line, "1", &file[OF_STATEMENT], &file[OF_PROOF]);
    call_of(&next, "1", &file[OF_STATEMENT], &file[OF_PROOF]);
    need(replace(&next, "2026-07-28", "1999-01-01") == 1 || setup_fault("cannot edit", "the call"), "line");
    talk_inside(&t);
    ok = turn_gives(&t, START, START_REPLY) && accepts_line(&t, 1, "1", &line, &file[OF_STATEMENT], 0)
        && refuses_line(&t, 1, "1", &next, "SESSION_REPLAY", NULL);
    return talk_end(&t) && ok;
}

/* X30 */
static int links_then_none(void)
{
    Talk t;
    int ok;
    start_with_a();
    keep(&statement_b, &record_b);
    keep(&other, &record_other);
    talk_inside(&t);
    ok = accepts(&t, "1", &statement_b, &proof_b, 2) && accepts(&t, "2", &other, &proof_other, 0);
    return talk_end(&t) && ok;
}

/* X32 (b). No reply comes before the LF. */
static int call_in_parts(void)
{
    Blob line = {NULL, 0}, end;
    Talk t;
    size_t third;
    int ok;
    keep_a();
    call_of(&line, "1", &file[OF_STATEMENT], &file[OF_PROOF]);
    third = line.n/3;
    end.p = line.p + line.n - 1;
    end.n = 1;
    talk_inside(&t);
    ok = talk_send(&t, (const char *)line.p, third) && talk_gets(&t, "the output before the LF", QUIET_MS, "")
        && talk_send(&t, (const char *)line.p + third, line.n - 1 - third)
        && talk_gets(&t, "the output before the LF", QUIET_MS, "")
        && accepts_line(&t, 0, "1", &end, &file[OF_STATEMENT], 0);
    return talk_end(&t) && ok;
}

/* X38 */
static void remove_records(void)
{
    if (rmdir(record_dir))
        _exit(127);
}

static int no_records(void)
{
    Talk t;
    int ok;
    kept.absent = 1;
    hook.prepare = remove_records;
    talk_inside(&t);
    ok = refuses(&t, "1", &file[OF_STATEMENT], &file[OF_PROOF], "SESSION_RECORD", NULL)
        && refuses(&t, "2", &file[OF_STATEMENT], &file[OF_PROOF], "SESSION_RECORD", NULL);
    return talk_end(&t) && ok;
}

/* X40. The command has as many open files at its end as at its start, or its exit is 3. */
static int files_before;

static int open_files(void)
{
    int fd, n = 0;
    for (fd = 0; fd < 256; ++fd)
        n += fcntl(fd, F_GETFD) != -1;
    return n;
}

static void count_files(void)
{
    files_before = open_files();
}

static void compare_files(void)
{
    if (open_files() != files_before)
        _exit(3);
}

static int many_calls(void)
{
    const Blob *a = &file[OF_STATEMENT], *w = &file[OF_PROOF];
    Talk t;
    int i, ok;
    keep_a();
    hook.prepare = count_files;
    hook.before_exit = compare_files;
    talk_inside(&t);
    ok = refuses_longer(&t, a, w, 7227905 - w->n, 1) && refuses_longer(&t, a, w, 7227907 - w->n, 1)
        && refuses(&t, "3", &nothing, &nothing, "SESSION_LENGTH", NULL) && accepts_a(&t, "4");
    for (i = 0; ok && i < 49; ++i)
        ok = replays_a(&t, "5");
    return talk_end(&t) && ok;
}

/* X45 */
static int escaped_verdict(void)
{
    Blob proof = {NULL, 0}, line = {NULL, 0};
    Talk t;
    int ok;
    keep_a();
    need(base64_add(&proof, &ones_proof), "base64");
    escaped_line(&line, &coded[OF_STATEMENT], &proof);
    need(text_add(&line, "\n"), "line");
    talk_inside(&t);
    ok = accepts_line(&t, 0, "1", &line, &file[OF_STATEMENT], 0);
    return talk_end(&t) && ok;
}

/* The command line in this process, with the same fake and the same object. */
static void verify_with_record(char **argv)
{
    char *words[] = {argv[0], argv[1], argv[2], "verify", proof_path, statement_path, NULL};
    kiln_inside(6, words);
}

static void verify_alone(char **argv)
{
    char *words[] = {argv[0], "verify", proof_path, statement_path, NULL};
    kiln_inside(4, words);
}

/* OBJECT gets an LF. */
static int cli_is(void (*command)(char **argv), const Blob *proof, int code, Blob *object)
{
    Blob got = {NULL, 0};
    Talk t;
    int ok;
    need(path_join(statement_path, sizeof(statement_path), workspace, "S")
         && path_join(proof_path, sizeof(proof_path), workspace, "P")
         && file_make(home, "S", &file[OF_STATEMENT], 0600) && file_make(home, "P", proof, 0600)
         && text_add(object, "\n"), "files");
    talk_inside_of(&t, command);
    talk_read(&t, REPLY_MS, &got);
    ok = bytes_are("the reply", &got, object);
    ok = talk_ends(&t, code) && ok;
    need(entry_remove(home, "S") && entry_remove(home, "P"), "files");
    return ok;
}

static int cli_first_use(void)
{
    Blob object = {NULL, 0};
    keep_a();
    accepted_object(&object, &file[OF_STATEMENT], 0);
    return cli_is(verify_with_record, &file[OF_PROOF], 0, &object);
}

static int cli_replay(void)
{
    Blob object = {NULL, 0};
    start_with_a();
    refused_object(&object, "SESSION_REPLAY", NULL);
    return cli_is(verify_with_record, &file[OF_PROOF], 1, &object);
}

static int cli_altered_proof(void)
{
    Blob object = {NULL, 0};
    refused_object(&object, "SESSION_PROOF", "AIR_CONSTRAINT");
    return cli_is(verify_with_record, &bad_proof, 1, &object);
}

static void verify_by_langc(char **argv)
{
    char *words[] = {argv[0], argv[1], argv[2], "verify", proof_path, statement_path, NULL};
    run_langc(words);
}

/* M03. The length 0 stops the check before the proof, so build/langc needs no real proof.
   Its two commands give the same object and make no record. */
static int plan_refused(void)
{
    Blob object = {NULL, 0};
    Talk t;
    int ok;
    memset(file[OF_STATEMENT].p + LENGTH_AT, 0, 4);
    talk_start(&t);
    ok = refuses(&t, "3", &file[OF_STATEMENT], &file[OF_PROOF], "SESSION_PLAN", "AIR_LENGTH");
    need(!close(t.in), "pipe");
    ok = talk_closes(&t, 0) && ok;
    refused_object(&object, "SESSION_PLAN", "AIR_LENGTH");
    return cli_is(verify_by_langc, &file[OF_PROOF], 1, &object) && ok;
}

/* X47 */
static int cli_no_work(void)
{
    Blob object = {NULL, 0};
    hook.no_work = 1;
    refused_object(&object, "SESSION_FILE", NULL);
    return cli_is(verify_alone, &file[OF_PROOF], 1, &object);
}

/* M19, M22, M23 and X15 (b) */
static int coded_check(const void *row)
{
    const DecodeRow *r = row;
    int of_proof = r->of != OF_STATEMENT, ok;
    Blob text = {NULL, 0};
    Talk t;
    edited(r, &text);
    talk_inside(&t);
    ok = refuses_texts(&t, "1", of_proof ? &coded[OF_STATEMENT] : &text, of_proof ? &text : &coded[OF_PROOF]);
    return talk_end(&t) && ok;
}

static const PlainRow verdicts[] = {
    {"M01 the first use of A", first_use}, {"M02 a replay, also in a new process", replay_twice},
    {"M03 an altered proof", altered_proof}, {"M04 a session with two links", two_links},
    {"M05 !!!! is not base64", bad_base64_inside}, {"M05 !!!! by build/langc", bad_base64_langc},
    {"M06 a long statement and the proof !!!!", bad_proof_text}, {"M07 two long statements", long_statement},
    {"M08 a call of 9747665 bytes, then a call", long_call}, {"M12 a call in the older form", older_form},
    {"M08 a request at the end of a long rest, then a call", long_rest},
    {"M15 a call after notifications/initialized", after_initialized}, {"M21 a call with no id, then a call", call_no_id},
    {"M01 the id after params", id_after_params},
    {"X09 two good initialize", two_initialize}, {"X19 (b) no memory for the work", no_work_memory},
    {"X19 (b) AIR_MEMORY from air_shape", no_shape_memory}, {"X19 (b) AIR_MEMORY from the check", no_check_memory},
    {"X22 notifications/cancelled", cancelled_call}, {"X24 SIGINT after the verdict", interrupt_after_call},
    {"X25 SIGINT in the check", interrupt_check}, {"X28 _meta in the older form", older_with_meta},
    {"X30 two links, then no link", links_then_none}, {"X32 (b) a call in three writes", call_in_parts},
    {"X38 no record directory", no_records}, {"X40 long proofs, empty strings and 50 calls", many_calls},
    {"X45 a call with escapes", escaped_verdict},
    /* Green before the code of the MCP verdict: the objects, the fake and the records are right. */
    {"M01 the same object from the command line", cli_first_use}, {"M02 the same from the command line", cli_replay},
    {"M03 the same from the command line", cli_altered_proof}, {"X47 the command line with no memory", cli_no_work}
};

static const PlainRow inside[] = {
    {"X19 (a) no memory for the line", no_line_memory}, {"X19 (a) no memory for the names", no_name_memory},
    {"X20 stdout is closed", closed_output}, {"X20 no reader and SIGPIPE ignored", no_reader_ignored},
    {"X23 SIGINT before the first line", interrupt_idle}, {"X23 a second SIGINT after file_end", interrupt_two_times},
    {"X23 the old action of SIGINT after two requests", action_returns},
    {"X26 SIGINT immediately before pselect", interrupt_before_wait},
    {"X27 SIGINT blocked at the start", interrupt_blocked}, {"X42 (a) SIGINT before the flush", interrupt_flush},
    {"X42 (b) SIGINT with a full pipe", interrupt_full_pipe}, {"X42 (c) SIGINT in a long reply", interrupt_long_reply},
    {"X43 (a) EIO from read", read_fault}, {"X43 (b) EBADF from pselect", wait_fault},
    {"X43 (c) stdin is closed", closed_input}, {"X43 (d) stdin is a directory", directory_input},
    {"X44 SIGINT in zeros with no LF", interrupt_zeros}, {"X44 SIGINT with a writer that does not stop", interrupt_writer}
};

static void talk_setup(const char *build)
{
    int n = snprintf(workspace, sizeof(workspace), "%s/s12-mcp.XXXXXX", build);
    int dir = open("test/s1", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    need(dir >= 0 && file_read(dir, "usage.err", &usage_text) && !close(dir), "usage.err");
    need(path_join(langc, sizeof(langc), build, "langc") && n > 0 && (size_t)n < sizeof(workspace) && mkdtemp(workspace),
         "workspace");
    home = open(workspace, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    need(home >= 0, "workspace");
}

static int ends_with(const Blob *b, size_t n, const char *end)
{
    return b->n == n && !memcmp(b->p + n - strlen(end), end, strlen(end));
}

/* The record of A, for another statement with the plan and the tags of A. */
static void record_of(const Blob *statement, Blob *out)
{
    need(record_a.n == 392 && blob_add(out, record_a.p, record_a.n), "record");
    memcpy(out->p + 8, statement->p + RUN_AT, 32);
    digest_of(statement->p, statement->n, out->p + 40);
    digest_of(out->p, 360, out->p + 360);
}

static void verdict_files(int dir)
{
    static const unsigned char three[7] = {3, 0, 0, 0, 255, 255, 255};
    const Blob *a = &file[OF_STATEMENT], *w = &file[OF_PROOF];
    Blob same = {NULL, 0}, text = {NULL, 0};
    need(file_read(dir, "A.record.bin", &record_a) && file_read(dir, "B.record.bin", &record_b)
         && file_read(dir, "B.bin", &statement_b) && wrap_proof(&statement_b, &proof_b), "records");
    record_of(a, &same);
    need(blob_same(&same, &record_a) || setup_fault("not the record of A:", "A.record.bin"), "records");
    need(blob_add(&other, a->p, a->n), "file");
    other.p[RUN_AT] ^= 1;
    record_of(&other, &record_other);
    need(wrap_proof(&other, &proof_other) && blob_add(&bad_proof, w->p, w->n) && blob_add(&ones_proof, w->p, 44)
         && blob_add(&ones_proof, three, sizeof(three)) && text_add(&marks, "!!!!"), "proof");
    bad_proof.p[bad_proof.n - 1] = 1;
    need(base64_add(&text, &ones_proof) && ends_with(&text, 68, "////"), "base64");
    blob_free(&same);
    blob_free(&text);
}

/* The edits of the rows need these lengths and last characters. */
static void files_make(void)
{
    static const unsigned char ones[5] = {255, 255, 255, 255, 255};
    int i, dir = open("test/s12", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    need(dir >= 0 && file_read(dir, "A.bin", &file[OF_STATEMENT]), "A.bin");
    need(wrap_proof(&file[OF_STATEMENT], &file[OF_PROOF]) && wrap_proof(&file[OF_STATEMENT], &file[OF_SLASHES])
         && blob_add(&file[OF_SLASHES], ones, sizeof(ones)), "proof");
    for (i = 0; i < FILE_KINDS; ++i)
        need(base64_add(&coded[i], &file[i]), "base64");
    need(ends_with(&coded[OF_STATEMENT], 884, "7u4=") && ends_with(&coded[OF_PROOF], 68, "AA==")
         && ends_with(&coded[OF_SLASHES], 72, "AP//////"), "base64");
    verdict_files(dir);
    need(!close(dir), "test/s12");
}

#undef main
int main(int argc, char **argv)
{
    Blob *made[] = {&usage_text, &record_a, &record_b, &record_other, &statement_b, &proof_b, &other, &proof_other,
                    &bad_proof, &ones_proof, &marks};
    int i;
    if (argc != 2) {
        fprintf(stderr, "usage: s12-mcp-test BUILD\n");
        return NO_RESULT;
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    files_make();
    RUN(tokens, token_check);
    RUN(lines, line_check);
    RUN(depths, depth_check);
    RUN(names, is_check);
    RUN(members, member_check);
    RUN(texts, decode_check);
    RUN(plain, plain_check);
    talk_setup(argv[1]);
    group = "langc ";
    RUN(usages, usage_check);
    RUN(talks, talk_check);
    RUN(tokens, echo_check);
    for (i = 0; i < (int)(sizeof(lines)/sizeof(*lines)); ++i)
        if (lines[i].want == JSON_SYNTAX)
            run_check(lines[i].name, broken_check, &lines[i]);
    RUN(depths, levels_check);
    RUN(talk_plain, plain_check);
    group = "inside ";
    RUN(inside, plain_check);
    RUN(verdicts, plain_check);
    for (i = 0; i < (int)(sizeof(texts)/sizeof(*texts)); ++i)
        if (!texts[i].want)
            run_check(texts[i].name, coded_check, &texts[i]);
    close(home);
    if (rmdir(workspace))
        printf("KEPT %s\n", workspace);
    for (i = 0; i < (int)(sizeof(made)/sizeof(*made)); ++i)
        blob_free(made[i]);
    for (i = 0; i < FILE_KINDS; ++i) {
        blob_free(&file[i]);
        blob_free(&coded[i]);
    }
    printf("s12 mcp: %s (%u checks, %u failures)\n", failures ? "FAILED" : "ok", checks, failures);
    return failures != 0;
}
