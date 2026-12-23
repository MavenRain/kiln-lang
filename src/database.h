#ifndef KILN_DATABASE_H
#define KILN_DATABASE_H

#include "store.h"
#include <sqlite3.h>

typedef enum { INSPECT, ADD_TEXT, UPDATE_TEXT, RENAME_NAME, QUERY_DB, EXPORT_TEXT } Verb;

typedef struct {
    const char *name, *kind;
    int passed;
} ResultRow;

struct PendingPin {
    char hash[HASH_LEN + 1];
    File *file;
    Text name;
    Position at;
    Job *through;
    Version *version;
    PendingPin *next;
};

struct Job {
    int affected, visiting, finished, failed;
    Version *version;
    Member *member;
    File *file;
    Item *item;
    PendingPin *pins, *last_pin;
    Job *next;
};

typedef struct QueryRow QueryRow;
struct QueryRow {
    QueryRow *next;
    int count;
    const char *fields[3];
};

struct Database {
    sqlite3 *handle;
    Verb verb;
    unsigned steps, depth, checked, known, reused, results;
    int writing, changes;
    unsigned pins;
    QueryRow *query;
    Source *imports;
    Diagnostic first;
    Job *first_pending, *last_pending;
    Job job[MEMBER_BOUND + 1];
    ResultRow rows[MEMBER_BOUND];
};

void store_command(File *file, const char *db, Verb verb, const char *a, const char *b);
int read_source(File *file, const char *path, char *source);
int query_form(const char *form);
void open_database(Session *s, const char *path, Verb verb);
void close_database(Session *s);
void sql(Session *s, const char *sql);
sqlite3_stmt *statement(Session *s, const char *sql);
void bind_text(Session *s, sqlite3_stmt *q, int column, const char *value);
void bind_id(Session *s, sqlite3_stmt *q, int column, int id);
int step_row(Session *s, sqlite3_stmt *q);
void done_row(Session *s, sqlite3_stmt *q);
const char *column_text(Session *s, sqlite3_stmt *q, int col);
int column_id(Session *s, sqlite3_stmt *q, int col);
const char *kind_name(Kind kind);
Kind stored_kind(Session *s, const char *name);
int is_name(const char *name, int qualified);
void store_fault(Session *s, const char *code, const char *message, const char *hint);
void no_entry(Session *s);
void conflict(Session *s, Position at);
void bad_name(Session *s);
void io_fault(Session *s);
void diagnostic_json(const Diagnostic *d);

Version *stored_version(Session *s, const char *hash);
Member *stored_module(Session *s, Token token);
void register_module(Session *s, Source *src);
int database_member(Session *s, Member *m, Item *item, Version *v, Global **links);
void store_version(Session *s, Member *m);
void refresh_dependents(Session *s);
void plan_update(Session *s, Source *src);
int defer_member(Session *s, Member *m, Item *item);
void check_member(Session *s, Member *m, Item *item);
void blocked_member(Session *s, Member *m, Kind kind);
void revisit(Session *s, Member *m, Item *item, Use *uses, unsigned count);
void run_query(Session *s, const char *form, const char *argument);
void rename_member(Session *s, const char *name, const char *new_name);
void export_store(Session *s, const char *directory);
int member_id(Session *s, const char *name);
const char *key_hash(Session *s, const char *argument, int require_hash);
const char *signature_hash(Session *s, const char *argument);

#endif
