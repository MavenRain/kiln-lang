#ifndef KILN_DATABASE_H
#define KILN_DATABASE_H

#include "store.h"
#include <signal.h>
#include <sqlite3.h>
#include <time.h>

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
/* Write an ASCII text as a JSON string. Each other byte would become a wrong character. */
void json_string(const char *text);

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

/* One raw token inside a line. A string has its quotes. */
typedef struct {
    unsigned char *p;
    size_t n;
} JsonSlice;

typedef enum { JSON_OK, JSON_SYNTAX, JSON_NAMES, JSON_MEMORY } JsonCode;

/* Test one line of n bytes: strict JSON in strict UTF-8, at most 64 open arrays
   and objects, no equal names in one object. The value is the token of the line. */
JsonCode json_check(unsigned char *line, size_t n, JsonSlice *value);
/* Count the members of an object that passed json_check. Each name gets the token
   of its value. An absent name gets p NULL. */
unsigned json_members(const JsonSlice *object, const char *const *names, unsigned count, JsonSlice *out);
/* 1 if the token is a string and its decoded text is this ASCII text, or 0. */
int json_is(const JsonSlice *string, const char *ascii);
/* Decode the JSON escapes and the base64 of a string token, in place. 1, or 0 for bad
   base64. */
int base64_decode(JsonSlice *string);

typedef enum { LINE_OK, LINE_LONG, LINE_MEMORY, LINE_END, LINE_FAULT, LINE_STOP } LineCode;

enum { INPUT_BLOCK = 65536 };

/* Before the first line, set the cap. All other bytes are 0. */
typedef struct {
    JsonSlice line;  /* the line of LINE_OK, with no LF. The next call changes it */
    size_t cap;      /* the most bytes of a line. The LF does not count */
    size_t room;     /* the size of the buffer at line.p, at most the cap */
    size_t at, have; /* the bytes of the block from at to have are not used yet */
    unsigned char block[INPUT_BLOCK];
} LineReader;

/* Read the next line of standard input. SIGINT is blocked at the call, and open
   is the mask without this block. */
LineCode line_read(LineReader *r, const sigset_t *open, volatile sig_atomic_t *stop);
void line_free(LineReader *r);

typedef enum { WAIT_READY, WAIT_TIME, WAIT_STOP, WAIT_FAULT } WaitCode;

/* Wait until FD has input (its end counts too), or takes output if WRITES is 1. END is a time of the
   monotonic clock, and NULL is no limit. */
WaitCode descriptor_wait(int fd, int writes, const struct timespec *end, const sigset_t *open, volatile sig_atomic_t *stop);

#endif
