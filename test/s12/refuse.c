/* Run the hand-written refusal cases R1 to R5 of the session contract
   against the command, the MCP tool and the HTTP server. Each part of a case has
   its own new directory. The tables are in cases.h and the edit notation is in edit.h. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include "harness.h"
#include "client.h"
#include "edit.h"
#include "cases.h"
#include "plan.h"

enum { LIMIT_MS = 20000, S9_AT = 48, S9_SIZE = 510, SYMBOLS = 3, GROUPS = 5 };
enum { D_S9_SIZE = 784, RULE_SIZE = 137 };
/* A fault shows this many bytes of a stream. An MCP reply to a refusal is shorter. */
enum { SHOWN = 480 };
/* The name of a record, ".target" and the end of the text. */
enum { TARGET_SIZE = 64 + 7 + 1 };

typedef struct {
    const char *title;
    const char *letters;
    unsigned ran, failed, open;
} Group;

/* All bytes of one part, and the expected state of its record directory. */
typedef struct {
    Blob x, proof, want, none;
    Blob record[2];
    char name[2][65];
    DirFile expect[2];
    const StateDef *state;
} Bench;

static Blob object[OBJ_COUNT];
static const char *plan_fault[OBJ_COUNT];
static Symbol symbol[SYMBOLS] = {{"@H(A)", {0}}, {"@H(B)", {0}}, {"@T(44*32,b0*32)", {0}}};
static const Symbols known = {symbol, SYMBOLS};
static char langc[S12_PATH];
static char workspace[S12_PATH];
static unsigned by_mcp; /* the parts that had a reply of the MCP tool too */
static unsigned by_http; /* the parts that had a server for one HTTP request too */

static Group group[GROUPS] = {
    {"R1 statement", "FS", 0, 0, 0}, {"R2 proof file", "P", 0, 0, 0}, {"R3 order", "O", 0, 0, 0},
    {"R4 links", "L", 0, 0, 0}, {"R5 replay", "U", 0, 0, 0},
};

static Group *group_of(const char *name)
{
    unsigned i;
    for (i = 0; i + 1 < GROUPS && !strchr(group[i].letters, name[0]); ++i) {
    }
    return &group[i];
}

static const Blob *object_at(Object o)
{
    return (unsigned)o < OBJ_COUNT ? &object[o] : NULL;
}

static int load(int dir, Object o, const char *name, size_t n)
{
    return file_read(dir, name, &object[o])
        && (object[o].n == n ? 1 : setup_fault("wrong length", name));
}

static int same_at(Object o, size_t off, const unsigned char *want, size_t n, const char *what)
{
    const Blob *b = object_at(o);
    return b && off <= b->n && n <= b->n - off && !memcmp(b->p + off, want, n)
        ? 1 : setup_fault("the base files do not agree", what);
}

static int add_word(Blob *b, unsigned v)
{
    unsigned char w[4];
    w[0] = v & 255;
    w[1] = v >> 8 & 255;
    w[2] = v >> 16 & 255;
    w[3] = v >> 24 & 255;
    return blob_add(b, w, 4);
}

/* A link of this slot to the same slot of the maker. */
static int add_link(Blob *b, unsigned slot, unsigned maker, const unsigned char digest[32])
{
    return add_word(b, slot) && blob_fill(b, maker, 32) && blob_add(b, digest, 32) && add_word(b, slot);
}

/* Make D from B. Its rules are P, P again, Q and R. R is Q with its files
   s/c and o/c. The representatives are the slots 0, 2 and 3, all with a
   hit. The tags are those of A for slots 0 and 2, and 33 for slot 3. */
static int base_d(void)
{
    static const unsigned decision[8] = {1, 0, 1, 1, 0, 0, 0, 0};
    const unsigned char *b = object[OBJ_B].p;
    unsigned char r[RULE_SIZE];
    Blob *d = &object[OBJ_D];
    unsigned i;
    int ok;
    memcpy(r, b + 217, RULE_SIZE);
    r[106] = r[121] = r[136] = 'c';
    ok = blob_add(d, b, 12) && blob_fill(d, 0x55, 32) && add_word(d, D_S9_SIZE)
        && blob_add(d, b + 48, 16) && add_word(d, 4) && blob_add(d, b + 68, 4)
        && add_word(d, 4) && blob_add(d, b + 76, 4)
        && blob_add(d, b + 80, RULE_SIZE) && blob_add(d, b + 80, RULE_SIZE)
        && blob_add(d, b + 217, RULE_SIZE) && blob_add(d, r, RULE_SIZE) && blob_add(d, b + 354, 12);
    for (i = 0; ok && i < 8; ++i)
        ok = add_word(d, decision[i]) && add_word(d, 0);
    ok = ok && blob_add(d, b + 430, 128)
        && add_word(d, 3) && blob_add(d, b + 562, 64) && blob_fill(d, 0x33, 32)
        && add_word(d, 3) && add_link(d, 0, 0x11, symbol[0].bytes)
        && add_link(d, 2, 0x11, symbol[0].bytes) && add_link(d, 3, 0x44, symbol[0].bytes)
        && blob_add(d, b + 774, 32);
    return ok && (d->n == 1184 ? 1 : setup_fault("wrong length", "D"));
}

/* Load the bases and compare them with each other. */
static int bases(void)
{
    unsigned char tag[68];
    Blob plan = {NULL, 0};
    int ok, dir = open("test/s12", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir < 0)
        return setup_fault("cannot open", "test/s12");
    ok = load(dir, OBJ_A, "A.bin", 662) && load(dir, OBJ_B, "B.bin", 806)
        && load(dir, OBJ_C, "C.bin", 806) && load(dir, OBJ_RECORD_A, "A.record.bin", 392)
        && load(dir, OBJ_RECORD_B, "B.record.bin", 392) && file_read(dir, "S9-HAND-A.bin", &plan)
        && (plan.n == S9_SIZE ? 1 : setup_fault("wrong length", "S9-HAND-A.bin"));
    close(dir);
    if (!ok)
        return 0;
    memcpy(tag, "K12T", 4);
    memset(tag + 4, 0x44, 32);
    memset(tag + 36, 0xb0, 32);
    digest_of(object[OBJ_A].p, object[OBJ_A].n, symbol[0].bytes);
    digest_of(object[OBJ_B].p, object[OBJ_B].n, symbol[1].bytes);
    digest_of(tag, sizeof(tag), symbol[2].bytes);
    ok = same_at(OBJ_A, S9_AT, plan.p, plan.n, "A and S9-HAND-A")
        && same_at(OBJ_A, 562, symbol[2].bytes, 32, "A and the tag of slot 0")
        && same_at(OBJ_RECORD_A, 40, symbol[0].bytes, 32, "the record of A and A")
        && same_at(OBJ_RECORD_B, 40, symbol[1].bytes, 32, "the record of B and B")
        && (sealed(&object[OBJ_RECORD_A]) ? 1 : setup_fault("wrong last field", "A.record.bin"))
        && (sealed(&object[OBJ_RECORD_B]) ? 1 : setup_fault("wrong last field", "B.record.bin"))
        && base_d();
    blob_free(&plan);
    return ok;
}

/* The S9 check must accept the S9 statement in A, B, C and D. */
static void plans(void)
{
    static const Object list[4] = {OBJ_A, OBJ_B, OBJ_C, OBJ_D};
    static const char *const names[4] = {"A", "B", "C", "D"};
    static const size_t sizes[4] = {S9_SIZE, S9_SIZE, S9_SIZE, D_S9_SIZE};
    unsigned i;
    for (i = 0; i < 4; ++i) {
        plan_fault[list[i]] = s9_check(object[list[i]].p + S9_AT, sizes[i]);
        printf("base %s: the S9 check gives %s\n", names[i],
               plan_fault[list[i]] ? plan_fault[list[i]] : "accepted");
    }
}

static int first_row(unsigned i)
{
    return !i || strcmp(case_table[i].name, case_table[i - 1].name);
}

static int last_row(unsigned i)
{
    return i + 1 == CASE_ROWS || strcmp(case_table[i].name, case_table[i + 1].name);
}

/* Each case name of R1 to R5 is in exactly one of the two tables. */
static int complete(void)
{
    static const char letters[] = "FSPOLU";
    static const unsigned counts[] = {8, 22, 15, 22, 17, 17};
    unsigned i, k, n, total = 0, rows = OPEN_ROWS;
    for (i = 0; i < CASE_ROWS; ++i)
        rows += first_row(i) ? 1 : 0;
    for (k = 0; k < sizeof(counts)/sizeof(counts[0]); ++k)
        for (n = 1; n <= counts[k]; ++n) {
            char name[16];
            unsigned hits = 0;
            snprintf(name, sizeof(name), "%c%02u", letters[k], n);
            for (i = 0; i < CASE_ROWS; ++i)
                hits += first_row(i) && !strcmp(case_table[i].name, name) ? 1 : 0;
            for (i = 0; i < OPEN_ROWS; ++i)
                hits += !strcmp(needs_real[i].name, name) ? 1 : 0;
            if (hits != 1)
                return setup_fault("the case is not in exactly one table", name);
            ++total;
        }
    return rows == total ? 1 : setup_fault("unknown case name", "tables");
}

static int size_is(const Blob *b, size_t n, const char *what)
{
    return b->n == n ? 1 : setup_fault("wrong length after the edits", what);
}

static const Blob *proof_subject(ProofOf of, const Bench *b)
{
    switch (of) {
    case OF_X:
        return &b->x;
    case OF_A:
        return object_at(OBJ_A);
    }
    return NULL;
}

static int plan_is(const Case *c, const Bench *b)
{
    switch (c->plan) {
    case PLAN_ANY:
        return 1;
    case PLAN_ACCEPTED:
        return b->x.n >= S9_AT + S9_SIZE && !s9_check(b->x.p + S9_AT, S9_SIZE)
            ? 1 : setup_fault("the S9 check refuses the edited S9 statement", c->name);
    }
    return 0;
}

static int make_bytes(const Case *c, Bench *b)
{
    const Blob *base = object_at(c->base), *subject = proof_subject(c->proof_of, b);
    Blob whole = {NULL, 0};
    int ok = base && subject && edit_apply(base, c->edit, &known, &b->x)
        && size_is(&b->x, c->length, "statement") && plan_is(c, b) && wrap_proof(subject, &whole)
        && size_is(&whole, 49, "W(X)") && edit_apply(&whole, c->proof_edit, &known, &b->proof)
        && size_is(&b->proof, c->proof_length, "proof file") && refusal_line(&b->want, c->code, NULL);
    blob_free(&whole);
    return ok;
}

/* An entry with mode 000 must be closed to this user also. */
static int closed_entry(int dir, const char *name)
{
    int fd = openat(dir, name, O_RDONLY | O_CLOEXEC);
    if (fd < 0 && errno == EACCES)
        return 1;
    if (fd >= 0)
        close(fd);
    return setup_fault("mode 000 is open, do not run as root", name);
}

static int closed_file(int dir, const char *name, const Blob *bytes)
{
    return file_make(dir, name, bytes, 0) && closed_entry(dir, name);
}

/* The text of a symbolic link that `place` makes. */
static void target_of(char out[TARGET_SIZE], const char *name)
{
    snprintf(out, TARGET_SIZE, "%s.target", name);
}

/* DIR has the path WHERE. */
static int place(int dir, const char *where, const char *name, const Blob *bytes, FileKind kind)
{
    char target[TARGET_SIZE], path[S12_PATH];
    int ok = 0;
    target_of(target, name);
    switch (kind) {
    case AS_FILE:
        return file_make(dir, name, bytes, 0600);
    case AS_ABSENT:
        return 1;
    case AS_DIR:
        ok = !mkdirat(dir, name, 0700);
        break;
    case AS_FIFO:
        ok = path_join(path, sizeof(path), where, name) && !mkfifo(path, 0600);
        break;
    case AS_CLOSED:
        return closed_file(dir, name, bytes);
    case AS_LINK:
        ok = file_make(dir, target, bytes, 0600) && !symlinkat(target, dir, name);
        break;
    case AS_LINK_DIR:
        ok = !mkdirat(dir, target, 0700) && !symlinkat(target, dir, name);
        break;
    case AS_LINK_ABSENT:
        ok = !symlinkat(target, dir, name);
        break;
    }
    return ok ? 1 : setup_fault("cannot place", name);
}

/* What a symbolic link in DIR has as its text, and a DIR that is one. */
static const char record_target[] = "../record.target";
static const char dir_target[] = "record.target";

/* The name of the directory with the records. */
static const char *records_in(const StateDef *s)
{
    return s && s->form == DIR_BY_LINK ? dir_target : "record";
}

/* DIR is open as AT. */
static int place_record(int dir, int at, DirForm form, const char *name, const Blob *bytes, unsigned mode)
{
    if (form == DIR_LINKED)
        return file_make(dir, "record.target", bytes, mode)
            && (symlinkat(record_target, at, name) ? setup_fault("cannot link", name) : 1);
    return mode ? file_make(at, name, bytes, mode) : closed_file(at, name, bytes);
}

static int place_state(int dir, const char *record, const Case *c, Bench *b)
{
    const StateDef *s = state_of(c->state);
    int at, ok = 1;
    unsigned i;
    if (!s || s->count > 2)
        return setup_fault("unknown state", c->name);
    b->state = s;
    if (!s->exists)
        return 1;
    if (s->form == DIR_AS_FILE)
        return file_make(dir, "record", &b->none, 0600);
    if (mkdirat(dir, records_in(s), 0700))
        return setup_fault("cannot make", "record");
    if (s->form == DIR_BY_LINK && symlinkat(dir_target, dir, "record"))
        return setup_fault("cannot link", "record");
    at = openat(dir, "record", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (at < 0)
        return setup_fault("cannot open", "record");
    for (i = 0; ok && i < s->count; ++i) {
        const StateFile *f = &s->file[i];
        const Blob *from = object_at(f->bytes);
        unsigned k;
        for (k = 0; k < 32; ++k)
            snprintf(b->name[i] + 2*k, 3, f->capitals ? "%02X" : "%02x", f->id);
        b->expect[i].name = b->name[i];
        b->expect[i].bytes = &b->record[i];
        b->expect[i].mode = f->mode;
        ok = from && edit_apply(from, f->edit, &known, &b->record[i])
            && (f->kind == AS_FILE ? place_record(dir, at, s->form, b->name[i], &b->record[i], f->mode)
                                   : place(at, record, b->name[i], &b->record[i], f->kind));
    }
    close(at);
    if (ok && s->form == DIR_CLOSED)
        ok = fchmodat(dir, "record", 0, 0) ? setup_fault("cannot close", "record")
                                           : closed_entry(dir, "record");
    return ok;
}

static void show(const Blob *b)
{
    size_t i;
    printf("%lu bytes \"", (unsigned long)b->n);
    for (i = 0; i < b->n && i < SHOWN; ++i)
        if (b->p[i] >= 32 && b->p[i] < 127)
            putchar(b->p[i]);
        else
            printf("\\x%02x", b->p[i]);
    printf("\"%s", b->n > SHOWN ? " and more" : "");
}

static int stream_same(const char *label, const char *what, const Blob *got, const Blob *want)
{
    if (blob_same(got, want))
        return 1;
    printf("FAIL %s %s: got ", label, what);
    show(got);
    printf(", want ");
    show(want);
    printf("\n");
    return 0;
}

/* Mode 000 hides what is in DIR. Test the mode, then open DIR and list it. */
static int closed_same(const char *record, const Bench *b, char *why, size_t size)
{
    struct stat st;
    if (lstat(record, &st) || !S_ISDIR(st.st_mode) || (st.st_mode & 07777) || chmod(record, 0700)) {
        snprintf(why, size, "it is not a directory with mode 0");
        return 0;
    }
    return dir_same(record, b->expect, b->state->count, why, size);
}

/* NAME is a symbolic link with the text WANT. */
static int link_is(int dir, const char *name, const char *want)
{
    char to[TARGET_SIZE];
    ssize_t n = readlinkat(dir, name, to, sizeof(to));
    return n >= 0 && (size_t)n == strlen(want) && !memcmp(to, want, (size_t)n);
}

/* Test the link, then put its target in its place and compare DIR as usual. */
static int linked_same(const char *record, const Bench *b, char *why, size_t size)
{
    char name[S12_PATH], target[S12_PATH];
    if (!path_join(name, sizeof(name), record, b->name[0])
        || !path_join(target, sizeof(target), record, record_target)
        || !link_is(AT_FDCWD, name, record_target) || rename(target, name)) {
        snprintf(why, size, "the symbolic link or its target is not there");
        return 0;
    }
    return dir_same(record, b->expect, b->state->count, why, size);
}

/* DIR must stay a symbolic link. Its target is compared as usual. */
static int by_link_same(const char *record, const Bench *b, char *why, size_t size)
{
    if (!link_is(AT_FDCWD, record, dir_target)) {
        snprintf(why, size, "it is not the symbolic link");
        return 0;
    }
    return dir_same(record, b->expect, b->state->count, why, size);
}

static int is_kind(int dir, const char *name, const StateFile *f)
{
    char target[TARGET_SIZE];
    struct stat st;
    if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW))
        return 0;
    target_of(target, name);
    switch (f->kind) {
    case AS_DIR:
        return S_ISDIR(st.st_mode) && (unsigned)(st.st_mode & 07777) == f->mode;
    case AS_FIFO:
        return S_ISFIFO(st.st_mode) && (unsigned)(st.st_mode & 07777) == f->mode;
    case AS_LINK_ABSENT:
        return link_is(dir, name, target);
    case AS_FILE:
    case AS_ABSENT:
    case AS_CLOSED:
    case AS_LINK:
    case AS_LINK_DIR:
        break;
    }
    return 0;
}

/* Test the kind of the one name and remove it. Then DIR must be empty. A
   directory with a file in it cannot be removed. */
static int kind_same(const char *record, const Bench *b, char *why, size_t size)
{
    int dir = open(record, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    int ok = dir >= 0 && is_kind(dir, b->name[0], b->state->file) && entry_remove(dir, b->name[0]);
    if (dir >= 0)
        close(dir);
    if (!ok) {
        snprintf(why, size, "the name of the record is not what the test made");
        return 0;
    }
    return dir_same(record, b->expect, 0, why, size);
}

static int form_same(const char *record, const Bench *b, char *why, size_t size)
{
    DirFile file = {NULL, NULL, 0600};
    switch (b->state->form) {
    case DIR_OPEN:
        return b->state->file[0].kind == AS_FILE
            ? dir_same(record, b->expect, b->state->count, why, size) : kind_same(record, b, why, size);
    case DIR_CLOSED:
        return closed_same(record, b, why, size);
    case DIR_AS_FILE:
        file.name = record;
        file.bytes = &b->none;
        return dir_file_same(AT_FDCWD, &file, why, size);
    case DIR_LINKED:
        return linked_same(record, b, why, size);
    case DIR_BY_LINK:
        return by_link_same(record, b, why, size);
    }
    return 0;
}

static int state_same(const char *label, const char *record, const Bench *b)
{
    char why[256] = "the directory is there, want no directory";
    int ok = b->state->exists ? form_same(record, b, why, sizeof(why)) : path_absent(record);
    if (!ok)
        printf("FAIL %s DIR after: %s\n", label, why);
    return ok;
}

static int exit_is(const char *label, const Outcome *r, int want)
{
    if (r->late)
        printf("FAIL %s: no exit in %d ms\n", label, LIMIT_MS);
    else if (r->signal)
        printf("FAIL %s: signal %d, want exit %d\n", label, r->signal, want);
    else if (r->code != want)
        printf("FAIL %s: exit %d, want %d\n", label, r->code, want);
    return !r->late && !r->signal && r->code == want;
}

/* The MCP reply for a refusal. LINE is the line of the command. Without its LF it is
   the structured content, and it is the text item as a JSON string. */
static int mcp_reply(Blob *out, const Blob *line)
{
    size_t i, n = line->n ? line->n - 1 : 0;
    int ok = text_add(out, "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"resultType\":\"complete\","
                           "\"content\":[{\"type\":\"text\",\"text\":\"");
    for (i = 0; ok && i < n; ++i)
        ok = (line->p[i] != '"' || text_add(out, "\\")) && blob_add(out, line->p + i, 1);
    return ok && text_add(out, "\"}],\"structuredContent\":") && blob_add(out, line->p, n)
        && text_add(out, ",\"isError\":true}}\n");
}

/* Row X37: the MCP tool gets the bytes of the two files and gives the LINE of the command. */
static int same_by_mcp(int dir, char *record, const Case *c, const char *label,
                       const Bench *b, const Blob *line)
{
    int ok;
    char title[48];
    char *argv[] = {langc, "--record", record, "mcp", NULL};
    Blob x = {NULL, 0}, proof = {NULL, 0}, call = {NULL, 0}, want = {NULL, 0};
    Outcome r;
    memset(&r, 0, sizeof(r));
    snprintf(title, sizeof(title), "%s by MCP", label);
    ok = base64_add(&x, &b->x) && base64_add(&proof, &b->proof)
        && (c->form == EXCHANGED ? call_line(&call, "1", &proof, &x) : call_line(&call, "1", &x, &proof))
        && text_add(&call, "\n") && file_make(dir, "call", &call, 0600) && mcp_reply(&want, line)
        && command_run(dir, argv, "call", label, LIMIT_MS, &r);
    if (ok) {
        ++by_mcp;
        ok = exit_is(title, &r, 0);
        ok = stream_same(title, "stdout", &r.out, &want) && ok;
        ok = stream_same(title, "stderr", &r.err, &b->none) && ok;
    }
    if (!entry_remove(dir, "call")) {
        printf("FAIL %s: cannot remove the input\n", title);
        ok = 0;
    }
    outcome_free(&r);
    blob_free(&x);
    blob_free(&proof);
    blob_free(&call);
    blob_free(&want);
    return ok;
}

/* The status comes from the code only. */
static int status_of(const char *code)
{
    return !strcmp(code, "SESSION_REPLAY") ? 409 : !strcmp(code, "SESSION_RECORD") ? 500 : 422;
}

/* Row Y1: the same bytes in one request. The body of the reply is the LINE of the command. */
static int same_by_http(char *record, const Case *c, const char *label, const Bench *b, const Blob *line)
{
    const int exchanged = c->form == EXCHANGED;
    char title[48];
    Blob got = {NULL, 0}, want = {NULL, 0};
    Server s;
    int ok;
    snprintf(title, sizeof(title), "%s by HTTP", label);
    if (!server_start(&s, langc, record, HTTP_ALARM_S))
        return 0;
    ++by_http;
    ok = server_ask(&s, exchanged ? &b->proof : &b->x, exchanged ? &b->x : &b->proof, HTTP_LIMIT_MS, &got);
    if (!ok)
        printf("FAIL %s: the reply has no end\n", title);
    ok = reply_add(&want, &got, status_of(c->code), line) && stream_same(title, "reply", &got, &want) && ok;
    ok = server_stop(&s, LIMIT_MS) && ok;
    ok = exit_is(title, &s.end, 130) && ok;
    ok = stream_same(title, "stdout", &s.end.out, &s.url) && ok;
    ok = stream_same(title, "stderr", &s.end.err, &b->none) && ok;
    outcome_free(&s.end);
    blob_free(&got);
    blob_free(&want);
    return ok;
}

/* `judge` tests the LINE of the command after this, and DIR after all runs. A server always has a
   DIR and opens it in step 5. So a link that is unknown with no DIR gets an empty one. */
static int same_by_servers(int dir, const char *where, const Case *c, const char *label,
                           const Bench *b, const Blob *line)
{
    const int empty = c->form == PLAIN && !strcmp(c->code, "SESSION_LINK_UNKNOWN");
    char record[S12_PATH];
    int ok;
    if (!path_join(record, sizeof(record), where, empty ? "empty" : "record"))
        return 0;
    if (empty && mkdirat(dir, "empty", 0700))
        return setup_fault("cannot make", "empty");
    ok = same_by_mcp(dir, record, c, label, b, line);
    ok = same_by_http(record, c, label, b, line) && ok;
    if (empty && !entry_remove(dir, "empty")) {
        printf("FAIL %s: cannot remove the empty DIR\n", label);
        ok = 0;
    }
    return ok;
}

/* Check all four results. One wrong result does not hide the next one. */
static int judge(const char *label, const char *record, const Bench *b, const Outcome *r)
{
    int ok = exit_is(label, r, 1);
    ok = stream_same(label, "stdout", &r->out, &b->want) && ok;
    ok = stream_same(label, "stderr", &r->err, &b->none) && ok;
    return state_same(label, record, b) && ok;
}

static int launch(int dir, const char *where, const Case *c, const char *label, Outcome *r)
{
    char record[S12_PATH], proof[S12_PATH], statement[S12_PATH];
    char *recorded[] = {langc, "--record", record, "verify", proof, statement, NULL};
    char *plain[] = {langc, "verify", proof, statement, NULL};
    char *exchanged[] = {langc, "--record", record, "verify", statement, proof, NULL};
    if (!path_join(record, sizeof(record), where, "record")
        || !path_join(proof, sizeof(proof), where, "proof")
        || !path_join(statement, sizeof(statement), where, "statement"))
        return 0;
    switch (c->form) {
    case RECORDED:
        return command_run(dir, recorded, NULL, label, LIMIT_MS, r);
    case PLAIN:
        return command_run(dir, plain, NULL, label, LIMIT_MS, r);
    case EXCHANGED:
        return command_run(dir, exchanged, NULL, label, LIMIT_MS, r);
    }
    return setup_fault("unknown form", label);
}

/* Remove only the names that this test made. A file of the command stays,
   and then its directory stays too. */
static void clean(int home, int dir, const char *where, const char *label, const Bench *b)
{
    static const char *const names[] = {
        "record", "record.target", "statement", "statement.target", "proof", "proof.target"
    };
    unsigned i;
    int at = openat(dir, records_in(b->state), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    for (i = 0; at >= 0 && i < 2; ++i)
        if (b->expect[i].name)
            entry_remove(at, b->expect[i].name);
    if (at >= 0)
        close(at);
    for (i = 0; i < sizeof(names)/sizeof(names[0]); ++i)
        entry_remove(dir, names[i]);
    if (unlinkat(home, label, AT_REMOVEDIR))
        printf("KEPT %s: it has a file that the test did not make\n", where);
}

static int run_part(int home, const Case *c)
{
    char label[32], where[S12_PATH], record[S12_PATH];
    static Bench b;
    Outcome r;
    int dir, ready, ok = 0;
    fault[0] = 0;
    errno = 0;
    memset(&b, 0, sizeof(b));
    memset(&r, 0, sizeof(r));
    snprintf(label, sizeof(label), "%s%s", c->name, c->part);
    if (!path_join(where, sizeof(where), workspace, label)
        || !path_join(record, sizeof(record), where, "record") || mkdirat(home, label, 0700)) {
        printf("SETUP %s: cannot make the case directory (errno %d)\n", label, errno);
        return 0;
    }
    dir = openat(home, label, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    ready = dir >= 0 && make_bytes(c, &b) && place(dir, where, "statement", &b.x, c->statement)
        && place(dir, where, "proof", &b.proof, c->proof) && place_state(dir, record, c, &b)
        && launch(dir, where, c, label, &r);
    if (ready) {
        ok = !strcmp(c->code, "SESSION_FILE") || same_by_servers(dir, where, c, label, &b, &r.out);
        ok = judge(label, record, &b, &r) && ok;
    }
    if (!ready || fault[0])
        printf("SETUP %s: %s\n", label, fault[0] ? fault : "cannot open the case directory");
    if (plan_fault[c->base])
        printf("SETUP %s: the S9 check refuses the base, %s\n", label, plan_fault[c->base]);
    ok = ok && ready && !fault[0] && !plan_fault[c->base];
    clean(home, dir, where, label, &b);
    if (dir >= 0)
        close(dir);
    outcome_free(&r);
    blob_free(&b.x);
    blob_free(&b.proof);
    blob_free(&b.want);
    blob_free(&b.record[0]);
    blob_free(&b.record[1]);
    return ok;
}

static void run_cases(int home)
{
    unsigned i;
    int ok = 1;
    for (i = 0; i < CASE_ROWS; ++i) {
        const Case *c = &case_table[i];
        ok = (first_row(i) ? 1 : ok) & run_part(home, c);
        if (last_row(i)) {
            Group *g = group_of(c->name);
            ++g->ran;
            g->failed += ok ? 0 : 1;
            if (ok)
                printf("PASS %s\n", c->name);
        }
    }
}

static int stop(const char *what)
{
    printf("SETUP %s: %s\n", what, fault);
    printf("s12 refuse: no case ran\n");
    return 2;
}

int main(int argc, char **argv)
{
    unsigned i, ran = 0, failed = 0, open_cases = 0;
    int home, n;
    if (argc != 2) {
        fprintf(stderr, "usage: s12-refuse-test BUILD\n");
        return 2;
    }
    if (!complete())
        return stop("tables");
    if (!bases())
        return stop("bases");
    if (!path_join(langc, sizeof(langc), argv[1], "langc"))
        return stop("command");
    n = snprintf(workspace, sizeof(workspace), "%s/s12-refuse.XXXXXX", argv[1]);
    if (n < 0 || (size_t)n >= sizeof(workspace) || !mkdtemp(workspace)) {
        setup_fault("cannot make a directory", argv[1]);
        return stop("workspace");
    }
    home = open(workspace, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (home < 0) {
        setup_fault("cannot open", workspace);
        return stop("workspace");
    }
    plans();
    run_cases(home);
    close(home);
    if (rmdir(workspace))
        printf("KEPT %s\n", workspace);
    for (i = 0; i < OPEN_ROWS; ++i) {
        printf("NEEDS-REAL %s: %s\n", needs_real[i].name, needs_real[i].need);
        ++group_of(needs_real[i].name)->open;
    }
    for (i = 0; i < GROUPS; ++i) {
        printf("%s: %u ran, %u failed, %u need a real proof\n", group[i].title, group[i].ran,
               group[i].failed, group[i].open);
        ran += group[i].ran;
        failed += group[i].failed;
        open_cases += group[i].open;
    }
    printf("X37: %u parts by MCP too\n", by_mcp);
    printf("Y1: %u parts by HTTP too\n", by_http);
    printf("s12 refuse: %u checks, %u failed, %u need a real proof\n", ran, failed, open_cases);
    return failed || open_cases ? 1 : 0;
}
