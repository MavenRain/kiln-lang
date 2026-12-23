#include "database.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* Rows in defs and deps are immutable. Only links and names follow
   edits. Row numbers survive rename and never enter a content hash. */
static const char schema[] =
    "CREATE TABLE modules(module TEXT PRIMARY KEY NOT NULL);"
    "CREATE TABLE defs(hash TEXT PRIMARY KEY NOT NULL,kind TEXT NOT NULL,"
    " text TEXT NOT NULL,type TEXT NOT NULL,type_hash TEXT NOT NULL,"
    " program BLOB NOT NULL,independent INTEGER NOT NULL,seal TEXT NOT NULL);"
    "CREATE INDEX signatures ON defs(type_hash);"
    "CREATE TABLE deps(owner TEXT NOT NULL REFERENCES defs(hash),"
    " slot INTEGER NOT NULL,dep TEXT NOT NULL REFERENCES defs(hash),"
    " PRIMARY KEY(owner,slot));"
    "CREATE INDEX reverse_deps ON deps(dep);"
    "CREATE TABLE names(id INTEGER PRIMARY KEY,"
    " module TEXT NOT NULL REFERENCES modules(module),name TEXT NOT NULL,"
    " hash TEXT NOT NULL REFERENCES defs(hash),UNIQUE(module,name));"
    "CREATE INDEX short_names ON names(name);"
    "CREATE INDEX by_hash ON names(hash);"
    "CREATE TABLE links(owner INTEGER NOT NULL REFERENCES names(id),"
    " slot INTEGER NOT NULL,target INTEGER NOT NULL REFERENCES names(id),"
    " PRIMARY KEY(owner,slot));"
    "CREATE INDEX reverse_links ON links(target);"
    "CREATE TABLE history(seq INTEGER PRIMARY KEY,id INTEGER NOT NULL REFERENCES names(id),"
    " hash TEXT NOT NULL REFERENCES defs(hash));"
    "CREATE INDEX revisions ON history(id);"
    "CREATE TABLE obligations(id INTEGER PRIMARY KEY REFERENCES names(id),"
    " kind TEXT NOT NULL,hash TEXT NOT NULL REFERENCES defs(hash));"
    "CREATE TABLE results(seq INTEGER PRIMARY KEY,id INTEGER NOT NULL REFERENCES names(id),"
    " hash TEXT NOT NULL REFERENCES defs(hash),kind TEXT NOT NULL,ok INTEGER NOT NULL);"
    "PRAGMA application_id=1263094862;PRAGMA user_version=1;";

void store_fault(Session *s, const char *code, const char *message, const char *hint)
{
    s->file->current = (Text){0};
    fail_session(s, (Position){0, 0}, code, message, hint);
}

void invalid_store(Session *s)
{
    store_fault(s, "STORE_INVALID", "invalid Kiln database", "use an intact S4 database");
}

void io_fault(Session *s)
{
    store_fault(s, "IO", "cannot access the store", "check the database path and permissions");
}

void no_entry(Session *s)
{
    store_fault(s, "STORE_MISSING", "unknown store entry", "check the database, name or hash");
}

void bad_name(Session *s)
{
    store_fault(s, "STORE_NAME", "invalid stored name", "use a module name and a simple member name");
}

void conflict(Session *s, Position at)
{
    fail_session(s, at, "STORE_CONFLICT", "name already has a definition",
                 "use update or choose a fresh name");
}

static void sql_error(Session *s, int rc)
{
    if (rc == SQLITE_INTERRUPT || rc == SQLITE_TOOBIG)
        limit(s);
    if (rc == SQLITE_ERROR || rc == SQLITE_CORRUPT || rc == SQLITE_NOTADB ||
        rc == SQLITE_CONSTRAINT || rc == SQLITE_MISMATCH)
        invalid_store(s);
    io_fault(s);
}

void sql(Session *s, const char *command)
{
    int rc = sqlite3_exec(s->db->handle, command, NULL, NULL, NULL);
    if (rc != SQLITE_OK)
        sql_error(s, rc);
}

sqlite3_stmt *statement(Session *s, const char *command)
{
    sqlite3_stmt *q = NULL;
    int rc = sqlite3_prepare_v2(s->db->handle, command, -1, &q, NULL);
    if (rc != SQLITE_OK)
        sql_error(s, rc);
    return q;
}

void bind_text(Session *s, sqlite3_stmt *q, int col, const char *value)
{
    int rc = sqlite3_bind_text(q, col, value, -1, SQLITE_TRANSIENT);
    if (rc != SQLITE_OK)
        sql_error(s, rc);
}

void bind_id(Session *s, sqlite3_stmt *q, int col, int id)
{
    if (sqlite3_bind_int(q, col, id) != SQLITE_OK)
        invalid_store(s);
}

int step_row(Session *s, sqlite3_stmt *q)
{
    int rc;
    search_step(s);
    rc = sqlite3_step(q);
    if (rc != SQLITE_DONE && rc != SQLITE_ROW)
        sql_error(s, rc);
    return rc == SQLITE_ROW;
}

void done_row(Session *s, sqlite3_stmt *q)
{
    if (step_row(s, q) || sqlite3_finalize(q) != SQLITE_OK)
        invalid_store(s);
}

const char *column_text(Session *s, sqlite3_stmt *q, int col)
{
    const char *p = (const char *)sqlite3_column_text(q, col);
    size_t n = (size_t)sqlite3_column_bytes(q, col);
    if (!p || n > MAX_BYTES || strlen(p) != n)
        invalid_store(s);
    return save_text(s, (Text){p, n});
}

int column_id(Session *s, sqlite3_stmt *q, int col)
{
    sqlite3_int64 id = sqlite3_column_int64(q, col);
    if (id <= 0 || id > MEMBER_BOUND)
        invalid_store(s);
    return (int)id;
}

static int single_number(Session *s, const char *command)
{
    sqlite3_stmt *q = statement(s, command);
    int result;
    if (!step_row(s, q))
        invalid_store(s);
    result = sqlite3_column_int(q, 0);
    done_row(s, q);
    return result;
}

static int progress(void *context)
{
    Database *db = context;
    return ++db->steps > 100000;
}

void open_database(Session *s, const char *path, Verb verb)
{
    Database *db;
    struct stat st;
    int flags = SQLITE_OPEN_READONLY;
    int write = verb == ADD_TEXT || verb == UPDATE_TEXT || verb == RENAME_NAME;
    if (stat(path, &st)) {
        if (errno != ENOENT)
            io_fault(s);
        if (verb == INSPECT)
            return;
    } else if (!S_ISREG(st.st_mode)) {
        io_fault(s);
    }
    s->db = db = reserve(s, sizeof(*db));
    db->verb = verb;
    if (write)
        flags = SQLITE_OPEN_READWRITE | (verb == ADD_TEXT ? SQLITE_OPEN_CREATE : 0);
    if (sqlite3_open_v2(path, &db->handle, flags, NULL) != SQLITE_OK)
        io_fault(s);
    sqlite3_busy_timeout(db->handle, 1500);
    sqlite3_limit(db->handle, SQLITE_LIMIT_LENGTH, 8 * MAX_BYTES);
    sqlite3_progress_handler(db->handle, 1000, progress, db);
    sql(s, "PRAGMA foreign_keys=ON;PRAGMA trusted_schema=OFF;");
    sql(s, write ? "BEGIN IMMEDIATE" : "BEGIN");
    db->writing = write;
    if (verb == ADD_TEXT && !single_number(s, "SELECT count(*) FROM sqlite_master"))
        sql(s, schema);
    if (single_number(s, "PRAGMA application_id") != 1263094862 ||
        single_number(s, "PRAGMA user_version") != 1)
        invalid_store(s);
}

/* Also close every statement left by the first refusal. Closing the
   connection rolls back a transaction even if the explicit rollback fails. */
void close_database(Session *s)
{
    sqlite3 *db = s->db ? s->db->handle : NULL;
    if (db) {
        sqlite3_stmt *q;
        sqlite3_progress_handler(db, 0, NULL, NULL);
        while ((q = sqlite3_next_stmt(db, NULL)) != NULL)
            sqlite3_finalize(q);
        if (!sqlite3_get_autocommit(db))
            sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
        sqlite3_close(db);
    }
}
