#include "database.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void json_string(const char *text)
{
    const unsigned char *p = (const unsigned char *)text;
    putchar('"');
    for (; *p; ++p) {
        if (*p == '"' || *p == '\\')
            printf("\\%c", *p);
        else if (*p == '\n')
            fputs("\\n", stdout);
        else if (*p < ' ' || *p >= 127)
            printf("\\u%04x", (unsigned)*p);
        else
            putchar(*p);
    }
    putchar('"');
}

void diagnostic_json(const Diagnostic *d)
{
    if (d->code) {
        /* Name tokens are ASCII identifiers. Messages and hints are fixed. */
        printf("{\"code\":\"%s\",\"def\":\"%.*s\",\"line\":%u,\"col\":%u,"
               "\"message\":\"%s\",\"hint\":\"%s\"}",
               d->code, (int)d->name.len, d->name.len ? d->name.data : "",
               d->at.line, d->at.col, d->message, d->hint);
    }
}

static void query_result(Database *db, const char *form)
{
    QueryRow *r;
    printf("{\"query\":\"%s\",\"rows\":[", form);
    for (r = db->query; r; r = r->next) {
        int i;
        putchar('[');
        for (i = 0; i < r->count; ++i) {
            if (i)
                putchar(',');
            json_string(r->fields[i]);
        }
        fputs(r->next ? "]," : "]", stdout);
    }
    puts("]}");
}

static int order_results(const void *a, const void *b)
{
    const ResultRow *x = a, *y = b;
    return strcmp(x->name, y->name);
}

static void response(Database *db, Verb verb, const char *a, Diagnostic *d)
{
    if (verb == ADD_TEXT || verb == UPDATE_TEXT) {
        unsigned i;
        printf("{\"ok\":%s,\"checked\":%u,\"known\":%u,\"reused\":%u,"
               "\"obligations\":[", d->code ? "false" : "true", db ? db->checked : 0,
               db ? db->known : 0, db ? db->reused : 0);
        if (db)
            qsort(db->rows, db->results, sizeof(ResultRow), order_results);
        for (i = 0; db && i < db->results; ++i) {
            ResultRow *r = &db->rows[i];
            if (i)
                putchar(',');
            fputs("{\"name\":", stdout);
            json_string(r->name);
            printf(",\"kind\":\"%s\",\"ok\":%s}", r->kind,
                   r->passed < 0 ? "null" : r->passed ? "true" : "false");
        }
        fputs("],\"diagnostics\":[", stdout);
    } else if (d->code) {
        fputs("{\"ok\":false,\"diagnostics\":[", stdout);
    } else {
        if (verb == QUERY_DB)
            query_result(db, a);
        else if (verb == RENAME_NAME)
            printf("{\"ok\":true,\"rows\":%d}\n", db->changes);
        else
            printf("{\"ok\":true,\"modules\":%d,\"pins\":%u}\n", db->changes, db->pins);
        return;
    }
    diagnostic_json(d);
    puts("]}");
}

static void source_write(Session *s, const char *path)
{
    File *file = s->root;
    size_t len;
    begin_session(s);
    file->arena = reserve(s, MAX_SLOTS * sizeof(Slot));
    if (!read_source(file, path, reserve(s, MAX_BYTES + 1)) ||
        !parse(file) || !print_file(file, s->scratch, &len))
        failed_file(s);
    resolve_file(s, path);
    refresh_dependents(s);
}

void store_command(File *file, const char *db, Verb verb, const char *a, const char *b)
{
    Session *s = calloc(1, sizeof(*s));
    if (!s) {
        refuse(file, (Position){0, 0}, "IO", "cannot access the store",
               "check the database path and permissions");
        response(NULL, verb, a, &file->error);
        return;
    }
    s->root = s->file = file;
    if (!setjmp(s->stop)) {
        open_database(s, db, verb);
        if (verb == QUERY_DB)
            run_query(s, a, b);
        else if (verb == RENAME_NAME)
            rename_member(s, a, b);
        else if (verb == EXPORT_TEXT)
            export_store(s, a);
        else
            source_write(s, a);
        sql(s, "COMMIT");
    }
    if (s->db && s->db->first.code) {
        file->error = s->db->first;
        if (file->error.name.len) {
            memcpy(file->error_name, file->error.name.data, file->error.name.len);
            file->error.name.data = file->error_name;
        }
    }
    close_database(s);
    response(s->db, verb, a, &file->error);
    release_session(s);
}
