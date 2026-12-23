/* Exercise the installed CLI in separate processes. Each suite has
   its own database. Compare both output streams and the exact exit. */
#define _XOPEN_SOURCE 700
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define SOURCE(n) "test/store/" n ".kiln"
#define EXPECT(n) "test/store/" n ".expected"
#define RUN(status, want, ...) do { \
    char *args[] = {"build/langc", "--db", database, __VA_ARGS__, NULL}; \
    invoke(status, EXPECT(want), args); \
} while (0)

#define FLAG "5c961bd560aacc8f494be12a924c1b15325b277ecb255053d6e9aa0860571cc7"
#define COPY "bc5dbe612937088a0255b3756f3c7af48b05cba62ead12a8125400347155af79"
#define QUERY(kind, key, result) RUN(0, result, "query", kind, key)

static char dir[64];
static char database[256], out[256], err[256];
enum { S4_PREVIEWS = 11 };
static unsigned commands, rollbacks, timeout, comparisons;
static char *preview;

#define PREVIEW(key, want) do { \
    if (preview) fail("unused preview"); \
    QUERY("affected", key, want); \
    preview = read_file(out); \
} while (0)
static const char *step;

static void fail(const char *why)
{
    fprintf(stderr, "s4 store: %s: %s (%s)\n", step, why, dir);
    exit(1);
}

static void db_path(const char *name)
{
    snprintf(database, sizeof(database), "%s/%s.db", dir, name);
}

static char *read_file(const char *path)
{
    FILE *file = fopen(path, "rb");
    char *bytes = calloc(1, 65537);
    size_t n;
    if (!file || !bytes)
        fail(path);
    n = fread(bytes, 1, 65536, file);
    if (n == 65536 || ferror(file) || fclose(file) || n != strlen(bytes))
        fail("invalid result size");
    return bytes;
}

static void error_line(char *buf, char *expected)
{
    const char *p = strstr(expected, "\"code\":");
    const char *q = strstr(expected, "\"line\":");
    char code[64], message[1024], hint[4096];
    unsigned line, column;
    if (!p || !q || sscanf(p, "\"code\":\"%63[^\"]", code) != 1 ||
        sscanf(q, "\"line\":%u,\"col\":%u,\"message\":\"%1023[^\"]\","
                  "\"hint\":\"%4095[^\"]\"", &line, &column, message, hint) != 4)
        fail("expected a diagnostic");
    snprintf(buf, 8192, "langc: %s: %u:%u: %s; %s\n",
             code, line, column, message, hint);
}

/* Compare the actual preview and update in addition to the two
   golden replies. Their sorted rows must agree, including blocked
   obligations. A name or kind cannot contain a JSON escape. */
static void compare_preview(const char *reply)
{
    const char *p = strstr(preview, "\"rows\":[");
    const char *q = strstr(reply, "\"obligations\":[");
    if (!p || !q)
        fail("missing affected list");
    p += strlen("\"rows\":[");
    q += strlen("\"obligations\":[");
    while (*p == '[') {
        char name[256], kind[16], row[320];
        int length = 0, n;
        if (sscanf(p, "[\"%255[^\"]\",\"%15[^\"]\"]%n", name, kind, &length) != 2 ||
            length <= 0)
            fail("invalid preview");
        n = snprintf(row, sizeof(row), "{\"name\":\"%s\",\"kind\":\"%s\",\"ok\":",
                     name, kind);
        if (n <= 0 || n >= (int)sizeof(row) || strncmp(q, row, (size_t)n))
            fail("preview and update differ");
        p += length;
        q = strchr(q + n, '}');
        if (!q)
            fail("invalid result row");
        ++q;
        if (*p == ',')
            ++p;
        if (*q == ',')
            ++q;
    }
    if (*p != ']' || *q != ']')
        fail("different obligation counts");
    free(preview);
    preview = NULL;
    ++comparisons;
}

static void invoke(int status, const char *expected, char **args)
{
    pid_t pid;
    int result;
    char *want, *got, *errors;
    char line[8192] = {0};
    step = expected;
    if (fflush(stdout))
        fail("flush before fork");
    pid = fork();
    if (pid < 0)
        fail("fork");
    if (!pid) {
        if (!freopen(out, "wb", stdout) || !freopen(err, "wb", stderr))
            _exit(126);
        if (timeout)
            alarm(timeout);
        execv(args[0], args);
        _exit(127);
    }
    while (waitpid(pid, &result, 0) < 0)
        if (errno != EINTR)
            fail("waitpid");
    want = read_file(expected);
    got = read_file(out);
    errors = read_file(err);
    if (status)
        error_line(line, want);
    if (!WIFEXITED(result) || WEXITSTATUS(result) != status ||
        strcmp(want, got) || strcmp(line, errors)) {
        fprintf(stderr, "expected exit %d and %s%sactual status %d and %s%s",
                status, want, line, result, got, errors);
        fail("CLI mismatch");
    }
    if (preview && !strcmp(args[3], "update"))
        compare_preview(got);
    free(want);
    free(got);
    free(errors);
    ++commands;
}

static sqlite3_stmt *prepare(sqlite3 *db, const char *sql)
{
    sqlite3_stmt *q = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &q, NULL) != SQLITE_OK)
        fail(sqlite3_errmsg(db));
    return q;
}

static void finish_query(sqlite3_stmt *q)
{
    if (sqlite3_finalize(q) != SQLITE_OK)
        fail("cannot complete query");
}

/* Encode the schema and every row, in rowid order. Keep lengths and
   storage classes so that text, blob, empty and NULL stay distinct. */
typedef struct {
    size_t size;
    unsigned tables;
    unsigned char bytes[4 * 1024 * 1024];
} Snapshot;

static Snapshot before, after;

static void append(Snapshot *snap, const void *bytes, size_t n)
{
    if (n > sizeof(snap->bytes) - snap->size)
        fail("snapshot limit");
    if (n)
        memcpy(snap->bytes + snap->size, bytes, n);
    snap->size += n;
}

static void save_row(Snapshot *snap, sqlite3_stmt *q)
{
    int i, count = sqlite3_column_count(q);
    append(snap, &count, sizeof(count));
    for (i = 0; i < count; ++i) {
        int type = sqlite3_column_type(q, i);
        const void *value = sqlite3_column_blob(q, i);
        int len = sqlite3_column_bytes(q, i);
        append(snap, &type, sizeof(type));
        append(snap, &len, sizeof(len));
        append(snap, value, (size_t)len);
    }
}

static void snapshot(Snapshot *snap, int omit_names)
{
    sqlite3 *db = NULL;
    sqlite3_stmt *tables;
    int rc;
    snap->size = snap->tables = 0;
    if (sqlite3_open_v2(database, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK)
        fail("missing database");
    tables = prepare(db, "SELECT name, sql FROM sqlite_master WHERE type='table' ORDER BY name");
    while ((rc = sqlite3_step(tables)) == SQLITE_ROW) {
        char *sql;
        sqlite3_stmt *q;
        const unsigned char *name = sqlite3_column_text(tables, 0);
        int names = !strcmp((const char *)name, "names");
        sql = sqlite3_mprintf("SELECT rowid,* FROM \"%w\" ORDER BY rowid", name);
        if (!sql)
            fail("snapshot query");
        save_row(snap, tables);
        ++snap->tables;
        if (!(omit_names && names)) {
            q = prepare(db, sql);
            while ((rc = sqlite3_step(q)) == SQLITE_ROW)
                save_row(snap, q);
            if (rc != SQLITE_DONE)
                fail("snapshot read");
            finish_query(q);
        }
        sqlite3_free(sql);
    }
    if (rc != SQLITE_DONE || snap->tables != 8)
        fail("expected eight store tables");
    finish_query(tables);
    tables = prepare(db, "PRAGMA foreign_key_check");
    if (sqlite3_step(tables) != SQLITE_DONE)
        fail("dangling database link");
    finish_query(tables);
    if (sqlite3_close(db) != SQLITE_OK)
        fail("close");
}

static void compare_snapshot(int omit_names)
{
    snapshot(&after, omit_names);
    if (before.size != after.size || memcmp(before.bytes, after.bytes, before.size))
        fail("changed table contents");
}

static void rolled_back(void)
{
    compare_snapshot(0);
    ++rollbacks;
}

static void expect_total(sqlite3 *db, const char *sql, int expected)
{
    sqlite3_stmt *q = prepare(db, sql);
    if (sqlite3_step(q) != SQLITE_ROW || sqlite3_column_int(q, 0) != expected ||
        sqlite3_step(q) != SQLITE_DONE)
        fail(sql);
    finish_query(q);
}

static void committed_tables(void)
{
    sqlite3 *db = NULL;
    char side[320], original[256];
    FILE *in, *copy;
    int c;
    const char *suffix[] = {"-journal", "-wal", "-shm"};
    unsigned i;
    step = "committed tables";
    if (sqlite3_open_v2(database, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK)
        fail("database");
    expect_total(db, "SELECT count(*) FROM modules", 4);
    expect_total(db, "SELECT count(*) FROM defs", 15);
    expect_total(db, "SELECT count(*) FROM deps", 17);
    expect_total(db, "SELECT count(*) FROM names", 10);
    expect_total(db, "SELECT count(*) FROM links", 8);
    expect_total(db, "SELECT count(*) FROM history", 17);
    expect_total(db, "SELECT count(*) FROM obligations", 5);
    expect_total(db, "SELECT count(*) FROM results", 9);
    expect_total(db, "SELECT count(*) FROM results r JOIN obligations o"
                     " ON o.id=r.id AND o.hash=r.hash AND o.kind=r.kind WHERE r.ok=1", 5);
    expect_total(db, "SELECT count(*) FROM names n JOIN deps d ON n.hash=d.owner"
                     " JOIN links l ON n.id=l.owner AND l.slot=d.slot"
                     " JOIN names t ON t.id=l.target WHERE d.dep=t.hash", 8);
    if (sqlite3_close(db) != SQLITE_OK)
        fail("close database");
    for (i = 0; i < 3; ++i) {
        snprintf(side, sizeof(side), "%s%s", database, suffix[i]);
        if (!access(side, F_OK) || errno != ENOENT)
            fail("side file left after close");
    }
    strcpy(original, database);
    db_path("portable");
    in = fopen(original, "rb");
    copy = fopen(database, "wb");
    if (!in || !copy)
        fail("portable copy");
    while ((c = fgetc(in)) != EOF)
        fputc(c, copy);
    if (ferror(copy) || ferror(in) || fclose(copy) || fclose(in))
        fail("database copy");
    RUN(0, "consumer", "check", "--json", SOURCE("False"));
    QUERY("affected", "Base.flag", "affected");
    QUERY("hash", FLAG, "hash");
    QUERY("history", "Base.flag", "history");
    strcpy(database, original);
}

static void compatible_caller(void)
{
    db_path("projection");
    RUN(0, "add", "add", SOURCE("Pair"));
    RUN(0, "first", "add", SOURCE("First"));
    PREVIEW("Pair.sample", "firstList");
    RUN(0, "bothChecked", "update", SOURCE("type/Pair"));
    db_path("unchanged");
    RUN(0, "add", "add", SOURCE("Base"));
    RUN(0, "use", "add", SOURCE("Use"));
    PREVIEW("Base.flag", "affected");
    RUN(0, "noOp", "update", SOURCE("same/Base"));
    RUN(0, "stable", "update", SOURCE("off/Base"));
    RUN(0, "noOp", "update", SOURCE("Base"));
    QUERY("name", "Use.wrap", "wrap");
}

static void store_suite(void)
{
    db_path("kiln");
    RUN(0, "add", "add", SOURCE("Base"));
    QUERY("name", "Base.flag", "base");
    QUERY("hash", FLAG, "hash");
    QUERY("type", "flag", "type");
    RUN(0, "same", "add", SOURCE("Twin"));
    RUN(0, "same", "update", SOURCE("same/Base"));
    snapshot(&before, 0);
    RUN(1, "conflict", "add", SOURCE("off/Base"));
    rolled_back();
    RUN(1, "invalid", "add", SOURCE("Invalid"));
    rolled_back();
    RUN(1, "missing", "query", "name", "Invalid.value");
    RUN(0, "use", "add", SOURCE("Use"));
    QUERY("name", "Use.copy", "copy");
    QUERY("name", "Use.wrap", "wrap");
    QUERY("refs", COPY, "refs");
    QUERY("callers", "flag", "callers");
    QUERY("dependents", FLAG, "dependents");
    QUERY("find-by-signature", "Bool", "signature");
    RUN(0, "pin", "add", SOURCE("Pin"));
    RUN(0, "consumer", "check", "--json", SOURCE("Consumer"));
    PREVIEW("Base.flag", "affected");
    QUERY("affected", "Twin.other", "none");
    RUN(0, "stable", "update", SOURCE("off/Base"));
    QUERY("name", "flag", "off");
    QUERY("name", "wrap", "changed");
    QUERY("name", "other", "twin");
    QUERY("history", "flag", "history");
    RUN(0, "consumer", "check", "--json", SOURCE("False"));
    committed_tables();
    RUN(0, "guard", "add", SOURCE("Guard"));
    PREVIEW("flag", "full");
    snapshot(&before, 0);
    RUN(1, "broken", "update", SOURCE("break/Base"));
    rolled_back();
    QUERY("history", "flag", "history");
    RUN(0, "consumer", "check", "--json", SOURCE("False"));
    RUN(0, "identity", "add", SOURCE("Identity"));
    RUN(0, "alpha", "update", SOURCE("changed/Identity"));
    RUN(0, "checkStored", "check", "--json", SOURCE("CheckStored"));
    QUERY("name", "Identity.id", "id");
    RUN(1, "nameTaken", "rename", "Identity.id", "second");
    RUN(1, "nameFault", "rename", "Identity.id", "def");
}

static void type_change(void)
{
    db_path("types");
    RUN(0, "add", "add", SOURCE("Base"));
    RUN(0, "use", "add", SOURCE("Use"));
    PREVIEW("Base.flag", "affected");
    snapshot(&before, 0);
    RUN(1, "typeFault", "update", SOURCE("type/Base"));
    rolled_back();
    QUERY("name", "flag", "base");
    db_path("isolated");
    RUN(0, "add", "add", SOURCE("Base"));
    RUN(0, "add", "update", SOURCE("type/Base"));
    QUERY("name", "flag", "zero");
}

static void check_rename(unsigned callers, unsigned hashes, const char *from, const char *to)
{
    sqlite3 *db = NULL;
    sqlite3_stmt *q;
    if (sqlite3_open_v2(database, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK)
        fail("database");
    q = prepare(db, "SELECT count(DISTINCT owner),count(DISTINCT n.hash) "
                    "FROM links l JOIN names n ON n.id=l.owner WHERE l.target="
                    "(SELECT id FROM names WHERE module='Base')");
    if (sqlite3_step(q) != SQLITE_ROW || sqlite3_column_int(q, 0) != (int)callers ||
        sqlite3_column_int(q, 1) != (int)hashes)
        fail("wrong caller count");
    finish_query(q);
    if (sqlite3_close(db) != SQLITE_OK)
        fail("close database");
    snapshot(&before, 1);
    RUN(0, "rename", "rename", (char *)from, (char *)to);
    compare_snapshot(1);
    RUN(1, "missing", "query", "name", (char *)from);
}

static void renames(void)
{
    db_path("rename");
    RUN(0, "add", "add", SOURCE("Base"));
    check_rename(0, 0, "Base.flag", "live");
    QUERY("name", "Base.live", "live");
    RUN(0, "fan", "add", SOURCE("fan/Clients"));
    check_rename(32, 1, "Base.live", "flag");
    QUERY("name", "Base.flag", "base");
}

static void exported_file(const char *dir_name, const char *name, const char *expected)
{
    char path[320];
    char *view, *source;
    snprintf(path, sizeof(path), "%s/%s.kiln", dir_name, name);
    source = read_file(expected);
    view = read_file(path);
    if (strcmp(view, source))
        fail("noncanonical export");
    free(view);
    free(source);
}

static void check_view(const char *view)
{
    struct dirent *entry;
    unsigned files = 0;
    DIR *d = opendir(view);
    if (!d)
        fail("open export");
    while ((entry = readdir(d)))
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, ".."))
            ++files;
    if (closedir(d) || files != 4)
        fail("expected just four exported files");
    exported_file(view, "Base", SOURCE("view/Base"));
    exported_file(view, "Use", SOURCE("view/Use"));
    exported_file(view, "Pin", SOURCE("view/Pin"));
    exported_file(view, "KilnPins", SOURCE("view/KilnPins"));
}

static void exports(void)
{
    char view[256], path[320];
    snprintf(view, sizeof(view), "%s/view", dir);
    db_path("views");
    RUN(0, "add", "add", SOURCE("Base"));
    RUN(0, "use", "add", SOURCE("Use"));
    RUN(0, "pin", "add", SOURCE("Pin"));
    RUN(0, "stable", "update", SOURCE("off/Base"));
    RUN(0, "rename", "rename", "Base.flag", "live");
    snapshot(&before, 0);
    RUN(0, "exported", "export", view);
    RUN(2, "occupied", "export", view);
    compare_snapshot(0);
    check_view(view);
    db_path("returned");
    snprintf(path, sizeof(path), "%s/Use.kiln", view);
    RUN(0, "recovered", "add", path);
    snprintf(path, sizeof(path), "%s/Pin.kiln", view);
    RUN(0, "recoveredPins", "add", path);
    QUERY("name", "Base.live", "liveOff");
    QUERY("name", "Use.wrap", "changed");
    QUERY("name", "Pin.hold", "oldHold");
    QUERY("affected", "Base.live", "affected");
    snprintf(view, sizeof(view), "%s/again", dir);
    RUN(0, "secondExport", "export", view);
    check_view(view);
    db_path("collision");
    RUN(0, "add", "add", SOURCE("Base"));
    RUN(0, "use", "add", SOURCE("Use"));
    RUN(0, "pin", "add", SOURCE("Pin"));
    RUN(0, "same", "add", SOURCE("KilnPins"));
    snprintf(view, sizeof(view), "%s/collision", dir);
    RUN(0, "secondExport", "export", view);
    exported_file(view, "KilnPins", SOURCE("KilnPins"));
    exported_file(view, "KilnPins1", SOURCE("view/KilnPins"));
    db_path("loop");
    RUN(0, "add", "add", SOURCE("Alpha"));
    RUN(0, "add", "add", SOURCE("Beta"));
    snapshot(&before, 0);
    RUN(1, "cycle", "update", SOURCE("cycle/Alpha"));
    rolled_back();
    RUN(1, "cycle", "update", SOURCE("cycle/Outer"));
    rolled_back();
    RUN(0, "add", "update", SOURCE("more/Alpha"));
    snprintf(view, sizeof(view), "%s/loop", dir);
    RUN(1, "unsupported", "export", view);
}

static void stronger_guards(void)
{
    db_path("distinct");
    RUN(0, "add", "add", SOURCE("Base"));
    RUN(0, "many", "add", SOURCE("many/Distinct"));
    check_rename(64, 64, "Base.flag", "live");
    QUERY("name", "Base.live", "live");
    db_path("sensitive");
    RUN(0, "add", "add", SOURCE("Base"));
    RUN(0, "add", "add", SOURCE("Sensitive"));
    snapshot(&before, 0);
    RUN(1, "sensitive", "update", SOURCE("off/Base"));
    rolled_back();
    db_path("aliases");
    RUN(0, "add", "add", SOURCE("Types"));
    RUN(0, "two", "add", SOURCE("Alias"));
    snapshot(&before, 0);
    RUN(1, "alias", "update", SOURCE("types/Types"));
    rolled_back();
    db_path("group");
    RUN(0, "add", "add", SOURCE("Base"));
    RUN(0, "group", "add", SOURCE("Group"));
    PREVIEW("flag", "groupList");
    snapshot(&before, 0);
    RUN(1, "groupFailed", "update", SOURCE("off/Base"));
    rolled_back();
    db_path("call");
    RUN(0, "add", "add", SOURCE("Base"));
    RUN(0, "function", "add", SOURCE("Function"));
    RUN(0, "call", "update", SOURCE("off/Base"));
    db_path("local");
    RUN(0, "local", "add", SOURCE("Local"));
    PREVIEW("flag", "localList");
    snapshot(&before, 0);
    RUN(1, "localFailed", "update", SOURCE("off/Local"));
    rolled_back();
    db_path("names");
    RUN(0, "add", "add", SOURCE("Base"));
    RUN(0, "multi", "check", "--json", SOURCE("Multi"));
    RUN(0, "same", "add", SOURCE("Shared"));
    RUN(1, "ambiguous", "query", "name", "flag");
    db_path("absent");
    RUN(2, "noDB", "query", "hash", FLAG);
}

/* Reuse every successful fixed S2 and S3 input. Their original
   expectations fix the typed prefix and the number of laws. A second
   process must reuse every definition and check every witness again. */
static int compare_name(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

static void replay_expected(const char *file, unsigned fresh, unsigned known,
                            char laws[][256], unsigned count)
{
    FILE *f = fopen(file, "wb");
    unsigned i;
    if (!f)
        fail("cannot write replay expectation");
    fprintf(f, "{\"ok\":true,\"checked\":%u,\"known\":%u,\"reused\":0,"
               "\"obligations\":[", fresh, known);
    for (i = 0; i < count; ++i)
        fprintf(f, "%s{\"name\":\"Model.%s\",\"kind\":\"law\",\"ok\":true}",
                i ? "," : "", laws[i]);
    fputs("],\"diagnostics\":[]}\n", f);
    if (ferror(f) || fclose(f))
        fail("replay expectation");
}

static void replay(const char *source, unsigned serial, unsigned typed, unsigned count)
{
    char path[256], want[256], store[48], names[64][256];
    unsigned n = 0;
    char *input = read_file(source), *line;
    FILE *f;
    char *add[] = {"build/langc", "--db", database, "add", path, NULL};
    char *update[] = {"build/langc", "--db", database, "update", path, NULL};
    snprintf(store, sizeof(store), "replay%u", serial);
    db_path(store);
    snprintf(path, sizeof(path), "%s/Model.kiln", dir);
    snprintf(want, sizeof(want), "%s/replay.expected", dir);
    f = fopen(path, "wb");
    if (!f || fputs(input, f) < 0 || fclose(f))
        fail("replay source");
    for (line = strtok(input, "\n"); line; line = strtok(NULL, "\n")) {
        if (!strncmp(line, "law ", 4)) {
            if (n == 64 || sscanf(line, "law %255[A-Za-z0-9_']", names[n]) != 1)
                fail("replay name");
            ++n;
        }
    }
    free(input);
    if (n != count || n > typed)
        fail("replay laws");
    qsort(names, n, sizeof(names[0]), compare_name);
    replay_expected(want, typed - n, 0, names, count);
    invoke(0, want, add);
    replay_expected(want, 0, typed - n, names, count);
    invoke(0, want, update);
}

static void replay_models(void)
{
    unsigned slice, programs = 0, definitions = 0, laws = 0;
    for (slice = 2; slice <= 3; ++slice) {
        char folder[32];
        DIR *stream;
        struct dirent *entry;
        snprintf(folder, sizeof(folder), "test/s%u", slice);
        stream = opendir(folder);
        if (!stream)
            fail("replay directory");
        while ((entry = readdir(stream))) {
            const char *dot = strrchr(entry->d_name, '.');
            char input[512], expected[512], *json;
            unsigned parsed, typed, count;
            int ok;
            if (!dot || strcmp(dot, ".kiln"))
                continue;
            snprintf(input, sizeof(input), "%s/%s", folder, entry->d_name);
            snprintf(expected, sizeof(expected), "%s/%.*s.expected", folder,
                     (int)(dot - entry->d_name), entry->d_name);
            step = input;
            json = read_file(expected);
            ok = sscanf(json, "{\"schema\":\"kiln-check-v1\",\"ok\":true,"
                              "\"counts\":{\"parsed\":%u,\"typed\":%u,"
                              "\"laws_discharged\":%u", &parsed, &typed, &count);
            free(json);
            if (ok != 3)
                continue;
            if (parsed != typed || typed < count)
                fail("replay counts");
            replay(input, ++programs, typed, count);
            definitions += typed - count;
            laws += count;
        }
        step = "replay totals";
        if (closedir(stream))
            fail("close replay directory");
    }
    if (programs != 53 || laws != 209)
        fail("replay coverage");
    printf("s4 replay: ok (%u files, %u known definitions, %u laws rechecked)\n",
           programs, definitions, laws);
}

static void exec_sql(sqlite3 *db, const char *sql)
{
    if (sqlite3_exec(db, sql, NULL, NULL, NULL) != SQLITE_OK)
        fail(sqlite3_errmsg(db));
}

static sqlite3 *open_test_database(void)
{
    sqlite3 *db;
    if (sqlite3_open_v2(database, &db, SQLITE_OPEN_READWRITE, NULL) != SQLITE_OK)
        fail("test database");
    return db;
}

static void faults_and_pins(void)
{
    sqlite3 *db;
    db_path("mixed");
    RUN(0, "add", "add", SOURCE("Base"));
    RUN(0, "mixed", "add", SOURCE("Mix"));
    RUN(0, "rename", "rename", "Base.flag", "live");
    PREVIEW("live", "mixedList");
    RUN(0, "mixedUpdate", "update", SOURCE("after/Base"));
    QUERY("history", "Base.live", "history");
    RUN(0, "readMix", "check", "--json", SOURCE("ReadMix"));
    db_path("nested");
    RUN(0, "local", "add", SOURCE("result/Local"));
    RUN(0, "listen", "add", SOURCE("Listen"));
    PREVIEW("Local.flag", "nestedList");
    snapshot(&before, 0);
    RUN(1, "nestedFail", "update", SOURCE("blocked/Touch"));
    rolled_back();
    PREVIEW("Local.flag", "nestedList");
    RUN(0, "nestedPass", "update", SOURCE("result/Touch"));
    /* Top reads the stored Mid before the update refreshes Mid.need.
       A supplied independent test also runs outside the affected set. */
    db_path("provisional");
    RUN(0, "topAdd", "add", SOURCE("Top"));
    QUERY("affected", "Base.flag", "topAffected");
    snapshot(&before, 0);
    RUN(1, "topBlocked", "update", SOURCE("off/Top"));
    rolled_back();
    QUERY("affected", "Base.flag", "topAffected");
    /* Guard precedes the update to Base and needs its new value through
       two omitted callers. Check the live links again after commit. */
    db_path("combined");
    RUN(0, "add", "add", SOURCE("Base"));
    RUN(0, "use", "add", SOURCE("Use"));
    RUN(0, "combined", "update", SOURCE("Combined"));
    PREVIEW("flag", "full");
    snapshot(&before, 0);
    RUN(1, "broken", "update", SOURCE("break/Base"));
    rolled_back();
    db_path("prefix-pin");
    RUN(0, "add", "add", SOURCE("Base"));
    snapshot(&before, 0);
    RUN(1, "forwardPin", "update", SOURCE("ForwardPin"));
    rolled_back();
    RUN(1, "manyPins", "update", SOURCE("ManyPins"));
    rolled_back();
    RUN(0, "prefixPin", "update", SOURCE("PrefixPin"));
    db_path("prefix-import");
    RUN(0, "add", "add", SOURCE("Base"));
    RUN(0, "prefixImport", "update", SOURCE("ReadPrefix"));
    /* A file selection does not extend the database in a read command.
       In a write, the next named import sees all the supplied members. */
    db_path("extended-add");
    RUN(0, "add", "add", SOURCE("Base"));
    RUN(1, "beforeExtension", "check", "--json", SOURCE("Extended"));
    RUN(0, "extended", "add", SOURCE("Extended"));
    db_path("extended");
    RUN(0, "add", "add", SOURCE("Base"));
    RUN(0, "extended", "update", SOURCE("Extended"));
    db_path("failures");
    RUN(0, "local", "add", SOURCE("result/Local"));
    snapshot(&before, 0);
    RUN(1, "blocked", "update", SOURCE("blocked/Local"));
    rolled_back();
    snapshot(&before, 0);
    RUN(1, "invalidName", "add", SOURCE("keyword/def"));
    rolled_back();
    snapshot(&before, 0);
    RUN(1, "bodyRejected", "add", SOURCE("body/Group"));
    rolled_back();
    snapshot(&before, 0);
    RUN(1, "missingModule", "add", SOURCE("missing/Failed"));
    rolled_back();
    snapshot(&before, 0);
    RUN(1, "late", "update", "test/s4/late.bad");
    rolled_back();
    db_path("sql");
    RUN(0, "add", "add", SOURCE("Base"));
    RUN(0, "use", "add", SOURCE("Use"));
    snapshot(&before, 0);
    RUN(1, "wrongType", "update", SOURCE("malformed/Base"));
    rolled_back();
    db = open_test_database();
    exec_sql(db, "BEGIN IMMEDIATE");
    snapshot(&before, 0);
    RUN(2, "busy", "update", SOURCE("off/Base"));
    rolled_back();
    exec_sql(db, "ROLLBACK");
    exec_sql(db, "CREATE TRIGGER stop_law BEFORE INSERT ON results WHEN NEW.kind='law'"
                 " BEGIN SELECT RAISE(ABORT,'test insert failure'); END");
    snapshot(&before, 0);
    RUN(1, "aborted", "update", SOURCE("off/Base"));
    rolled_back();
    exec_sql(db, "DROP TRIGGER stop_law");
    exec_sql(db, "UPDATE defs SET program=zeroblob(length(program))");
    if (sqlite3_close(db) != SQLITE_OK)
        fail("test database close");
    RUN(1, "checkDamaged", "check", "--json", SOURCE("Recovered"));
    snapshot(&before, 0);
    RUN(1, "damaged", "add", SOURCE("same/Base"));
    rolled_back();
    db_path("foreign");
    if (sqlite3_open(database, &db) != SQLITE_OK)
        fail("test schema");
    exec_sql(db, "CREATE TABLE unrelated(x)");
    if (sqlite3_close(db) != SQLITE_OK)
        fail("close test schema");
    RUN(1, "badDB", "query", "name", "Base.flag");
}

static void canonical_forms(void)
{
    db_path("forms");
    RUN(0, "tools", "add", SOURCE("Build.Tools"));
    QUERY("name", "Build.Tools.M", "fieldM");
    QUERY("name", "Build.Tools.A", "fieldA");
    QUERY("name", "Build.Tools.B", "fieldB");
    QUERY("name", "Build.Tools.alias", "fieldalias");
    QUERY("name", "Build.Tools.lhs", "fieldlhs");
    QUERY("name", "Build.Tools.rhs", "fieldrhs");
    QUERY("name", "Build.Tools.local", "fieldlocal");
    RUN(0, "callTools", "check", "--json", SOURCE("CallTools"));
    RUN(0, "writeTools", "add", SOURCE("CallTools"));
    RUN(0, "add", "add", SOURCE("Dependent"));
    QUERY("find-by-signature", "Bool -> Bool -> Bool", "lookupTool");
    QUERY("find-by-signature", "Bool-> (Bool -> Bool)", "lookupTool");
    QUERY("find-by-signature", "(side : Bool) -> Path Bool side side", "signatureDep");
    QUERY("find-by-signature", "Build.Tools.A", "signatureGlobal");
    RUN(1, "badSignature", "query", "find-by-signature", "Bool ->");
    db_path("archive");
    RUN(0, "archive", "add", SOURCE("Archive"));
    RUN(0, "callTools", "check", "--json", SOURCE("CallTools"));
}

static void chain_file(const char *path, unsigned count)
{
    unsigned i;
    FILE *file = fopen(path, "wb");
    if (!file)
        fail(path);
    fprintf(file, "def n1 : Bool := %s\n", count == 1 ? "false" : "true");
    for (i = 2; i <= count; ++i)
        fprintf(file, "def n%u : Bool := n%u\n", i, i - 1);
    if (ferror(file) || fclose(file))
        fail("write chain");
}

/* Use an idle FIFO as a source and as a database. Bound each child
   so a reader waiting for a writer fails this check. */
static void regular_inputs(void)
{
    char pipe_name[sizeof(database)];
    db_path("pipe");
    if (mkfifo(database, 0600))
        fail("create input pipe");
    strcpy(pipe_name, database);
    db_path("input");
    RUN(0, "add", "add", SOURCE("Base"));
    snapshot(&before, 0);
    timeout = 3;
    RUN(2, "pipeCheck", "check", "--json", pipe_name);
    RUN(2, "pipeUpdate", "update", pipe_name);
    rolled_back();
    db_path("pipe");
    RUN(2, "noDB", "query", "name", "Base.flag");
    timeout = 0;
}

static void store_limits(void)
{
    char path[320];
    int i;
    char long_name[252], full[256] = "Edge.";
    for (i = 0; i < 25; ++i)
        memcpy(full + 5 + 10 * i, "abcdefghij", 10);
    db_path("long");
    RUN(0, "add", "add", SOURCE("Edge"));
    QUERY("name", full, "length");
    snapshot(&before, 0);
    RUN(1, "invalidName", "add", SOURCE("long/Edge"));
    rolled_back();
    memset(long_name, 'n', 251);
    long_name[251] = 0;
    RUN(1, "nameFault", "rename", full, long_name);
    rolled_back();
    db_path("chain");
    snprintf(path, sizeof(path), "%s/Chain.kiln", dir);
    chain_file(path, 128);
    RUN(0, "chain", "add", path);
    snapshot(&before, 0);
    chain_file(path, 129);
    RUN(1, "chainLimit", "add", path);
    rolled_back();
    chain_file(path, 1);
    RUN(0, "chainEdit", "update", path);
    for (i = 33; i >= 1; --i) {
        FILE *file;
        snprintf(path, sizeof(path), "%s/File%d.kiln", dir, i);
        file = fopen(path, "wb");
        if (!file)
            fail("import chain");
        if (i < 33)
            fprintf(file, "import \"File%d.kiln\"\n", i + 1);
        if (ferror(file) || fclose(file))
            fail("import chain write");
        if (i == 2)
            RUN(0, "files", "check", "--json", path);
        if (i == 1)
            RUN(1, "fileLimit", "check", "--json", path);
    }
    puts("s4 limits: ok (32 files, 128 levels, 127 caller typings reused)");
}

static void build_items(void)
{
    char view[128], root[192];
    unsigned start = commands, earlier = rollbacks;
    db_path("build");
    RUN(0, "add", "add", SOURCE("Base"));
    RUN(0, "baked", "add", SOURCE("Bake"));
    snapshot(&before, 0);
    RUN(1, "failBuild", "add", SOURCE("FailBuild"));
    rolled_back();
    RUN(1, "missing", "query", "name", "FailBuild.other");
    snapshot(&before, 0);
    PREVIEW("Bake.a", "bakeAffected");
    RUN(1, "lostTarget", "update", SOURCE("lost/Bake"));
    rolled_back();
    PREVIEW("Base.flag", "bakeAffected");
    RUN(0, "rebaked", "update", SOURCE("off/Base"));
    RUN(0, "bakeConsumer", "check", "--json", SOURCE("ObserveBake"));
    RUN(0, "rename", "rename", "Bake.a", "renamed");
    RUN(0, "renamedPlan", "plan", SOURCE("PlanBake"), "demo");
    snprintf(view, sizeof(view), "%s/plans", dir);
    RUN(0, "viewBuild", "export", view);
    if (preview || comparisons != S4_PREVIEWS + 2 || rollbacks != earlier + 2)
        fail("missing build store result");
    db_path("proofs");
    RUN(0, "addProofs", "add", SOURCE("ReplayBuild"));
    RUN(0, "replayProofs", "update", SOURCE("ReplayBuild"));
    snprintf(view, sizeof(view), "%s/proofs", dir);
    RUN(0, "exportProofs", "export", view);
    snprintf(root, sizeof(root), "%s/ReplayBuild.kiln", view);
    db_path("restored");
    RUN(0, "addProofs", "add", root);
    RUN(0, "replayProofs", "update", root);
    RUN(0, "addRanks", "add", "test/s5/rankProof.kiln");
    RUN(0, "replayRanks", "update", "test/s5/rankProof.kiln");
    snprintf(view, sizeof(view), "%s/ranks", dir);
    RUN(0, "exportRanks", "export", view);
    db_path("allRanks");
    snprintf(root, sizeof(root), "%s/ReplayBuild.kiln", view);
    RUN(0, "addProofs", "add", root);
    snprintf(root, sizeof(root), "%s/rankProof.kiln", view);
    RUN(0, "addRanks", "add", root);
    RUN(0, "replayRanks", "update", root);
    db_path("roots");
    RUN(0, "addRoots", "add", SOURCE("RootShift"));
    RUN(0, "knownRoots", "update", SOURCE("RootShift"));
    snapshot(&before, 0);
    RUN(1, "shifted", "update", SOURCE("off/RootShift"));
    rolled_back();
    RUN(0, "knownRoots", "update", SOURCE("RootShift"));
    if (commands != start + 27 || rollbacks != earlier + 3)
        fail("incomplete build store checks");
    printf("s5 store: ok (%u commands, %u all-table rollbacks, live and pinned tools, "
           "2 previews, rename, plan, export)\n", commands - start, rollbacks - earlier);
    puts("s5 replay: ok (7 modules, 80 definitions, 24 laws, before and after export)");
    puts("s5 ranks: ok (9 modules, 86 direct definitions and 23 laws, 97 known and 26 laws on update)");
}

static void effect_items(void)
{
    char view[128], root[192];
    unsigned start = commands, earlier = rollbacks;
    db_path("effects");
    RUN(0, "effectAdd", "add", SOURCE("EffectStore"));
    RUN(0, "effectUpdate", "update", SOURCE("EffectStore"));
    snapshot(&before, 0);
    RUN(1, "effectLost", "update", SOURCE("lost/EffectStore"));
    rolled_back();
    snprintf(view, sizeof(view), "%s/effects", dir);
    RUN(0, "effectView", "export", view);
    compare_snapshot(0);
    db_path("effectCopy");
    snprintf(root, sizeof(root), "%s/EffectStore.kiln", view);
    RUN(0, "effectAdd", "add", root);
    RUN(0, "effectUpdate", "update", root);
    if (commands != start + 6 || rollbacks != earlier + 1)
        fail("incomplete effect replay");
    puts("s6 store: ok (6 commands, 1 all-table rollback, 37 definitions and 4 laws replayed)");
}

static void circuit_items(void)
{
    char view[128], root[192];
    unsigned start = commands, earlier = rollbacks;
    db_path("circuits");
    RUN(0, "airUpdate", "add", "test/s9/Empty.kiln");
    RUN(0, "airUpdate", "update", "test/s9/Empty.kiln");
    snapshot(&before, 0);
    RUN(1, "airLost", "update", "test/s9/lost/Empty.kiln");
    rolled_back();
    snprintf(view, sizeof(view), "%s/circuits", dir);
    RUN(0, "airView", "export", view);
    compare_snapshot(0);
    db_path("circuitCopy");
    snprintf(root, sizeof(root), "%s/Empty.kiln", view);
    RUN(0, "airUpdate", "add", root);
    RUN(0, "airUpdate", "update", root);
    if (commands != start + 6 || rollbacks != earlier + 1)
        fail("incomplete circuit replay");
    puts("s9 store: ok (6 commands, 1 all-table rollback, 1 circuit and 1 law replayed)");
}

int main(void)
{
    step = "setup";
    unsigned attempt;
    for (attempt = 0; attempt < 128; ++attempt) {
        snprintf(dir, sizeof(dir), "build/s4.%ld.%u", (long)getpid(), attempt);
        if (!mkdir(dir, 0700))
            break;
        if (errno != EEXIST)
            fail("directory");
    }
    if (attempt == 128)
        fail("directory limit");
    snprintf(out, sizeof(out), "%s/out", dir);
    snprintf(err, sizeof(err), "%s/err", dir);
    store_suite();
    type_change();
    renames();
    exports();
    stronger_guards();
    faults_and_pins();
    canonical_forms();
    regular_inputs();
    store_limits();
    compatible_caller();
    replay_models();
    printf("s4 store: ok (%u commands, %u all-table rollbacks, %u tables)\n",
           commands, rollbacks, after.tables);
    puts("s4 typing: ok (3 known, 2 stable callers reused, new type and caller checked)");
    if (preview || comparisons != S4_PREVIEWS)
        fail("incomplete preview comparisons");
    printf("s4 affected: ok (%u exact comparisons, up to 6 obligations)\n", comparisons);
    puts("s4 copy: ok (one closed file, all rows and live links checked)");
    puts("s4 rename: ok (0, 32 and 64 names, 0, 1 and 64 caller hashes, 1 row each)");
    puts("s4 gate: ok");
    build_items();
    effect_items();
    circuit_items();
    return 0;
}
