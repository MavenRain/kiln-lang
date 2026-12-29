#include "database.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <time.h>
#include <unistd.h>

void json_string(const char *text)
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

/* The reader of the MCP command. Its input is hostile. So no function calls itself,
   and no work grows with the square of the length of a line. */
enum { JSON_DEPTH = 64 };

/* Two values above each code point: the closing quote, and a fault. */
enum { TEXT_END = 0x110000, TEXT_FAULT };

/* The names of all open objects, those of the inner object last. */
typedef struct {
    const unsigned char **p; /* the first byte after the quote of each name */
    size_t n, room;
} NameList;

static unsigned escape_unit(const unsigned char **at)
{
    unsigned unit = 0, i, c;
    for (i = 0; i < 4; ++i, ++*at) {
        c = **at;
        if (c >= '0' && c <= '9')
            c -= '0';
        else if ((c | 32) >= 'a' && (c | 32) <= 'f')
            c = (c | 32) - 'a' + 10;
        else
            return TEXT_FAULT;
        unit = unit << 4 | c;
    }
    return unit;
}

/* The character of an escape, from the byte after the backslash. */
static unsigned escape(const unsigned char **at)
{
    static const char letters[] = "\"\\/bfnrt", values[] = "\"\\/\b\f\n\r\t";
    unsigned c = *(*at)++, low;
    const char *found = c ? strchr(letters, (int)c) : NULL;
    if (found)
        return (unsigned char)values[found - letters];
    c = c == 'u' ? escape_unit(at) : TEXT_FAULT;
    if (c < 0xd800 || c > 0xdfff)
        return c;
    if (c > 0xdbff || (*at)[0] != '\\' || (*at)[1] != 'u')
        return TEXT_FAULT;
    *at += 2;
    low = escape_unit(at);
    return low < 0xdc00 || low > 0xdfff ? TEXT_FAULT : 0x10000 + ((c - 0xd800) << 10) + low - 0xdc00;
}

/* The next character of a string, raw or from an escape. The closing quote gives
   TEXT_END again and again. No path reads past that quote. */
static unsigned character(const unsigned char **at)
{
    static const unsigned least[] = {0, 0x80, 0x800, 0x10000};
    unsigned c = **at, more, i;
    if (c == '"')
        return TEXT_END;
    ++*at;
    if (c == '\\')
        return escape(at);
    if (c < 0x80)
        return c < ' ' ? TEXT_FAULT : c;
    more = (c >= 0xc0) + (c >= 0xe0) + (c >= 0xf0);
    if (!more || c > 0xf4)
        return TEXT_FAULT;
    c &= 0x3fu >> more;
    for (i = 0; i < more; ++i, ++*at) {
        if ((**at & 0xc0) != 0x80)
            return TEXT_FAULT;
        c = c << 6 | (**at & 0x3fu);
    }
    return c < least[more] || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff) ? TEXT_FAULT : c;
}

/* White space inside a line. The line has no LF. */
static unsigned char *blank_end(unsigned char *p, const unsigned char *end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r'))
        ++p;
    return p;
}

/* The end of the string token at p, or NULL without a closing quote. The text is not
   tested. */
static unsigned char *string_end(unsigned char *p, const unsigned char *end)
{
    for (++p; p < end && *p != '"'; ++p)
        p += *p == '\\' && end - p > 1;
    return p < end ? p + 1 : NULL;
}

/* The end of the string token at p, or NULL for a syntax fault. */
static unsigned char *text_end(unsigned char *p, const unsigned char *end)
{
    unsigned char *after = p < end && *p == '"' ? string_end(p, end) : NULL;
    const unsigned char *at;
    unsigned c;
    if (!after)
        return NULL;
    at = p + 1;
    do {
        c = character(&at);
    } while (c < TEXT_END);
    return c == TEXT_END ? after : NULL;
}

/* The end of one or more digits, or NULL. */
static unsigned char *digits_end(unsigned char *p, const unsigned char *end)
{
    unsigned char *start = p;
    while (p < end && *p >= '0' && *p <= '9')
        ++p;
    return p > start ? p : NULL;
}

/* The end of the number, true, false or null at p, or NULL for a syntax fault. */
static unsigned char *plain_end(unsigned char *p, const unsigned char *end)
{
    static const char *const words[] = {"true", "false", "null"};
    unsigned i;
    for (i = 0; i < 3; ++i) {
        size_t n = strlen(words[i]);
        if ((size_t)(end - p) >= n && !memcmp(p, words[i], n))
            return p + n;
    }
    p += p < end && *p == '-';
    p = p < end && *p == '0' ? p + 1 : digits_end(p, end);
    if (p && p < end && *p == '.')
        p = digits_end(p + 1, end);
    if (p && p < end && (*p == 'e' || *p == 'E')) {
        ++p;
        p += p < end && (*p == '+' || *p == '-');
        p = digits_end(p, end);
    }
    return p;
}

static int name_add(NameList *names, const unsigned char *p)
{
    if (names->n == names->room) {
        size_t room = names->room ? 2*names->room : 64;
        const unsigned char **grown = realloc(names->p, room*sizeof(*grown));
        if (!grown)
            return 0;
        names->p = grown;
        names->room = room;
    }
    names->p[names->n++] = p;
    return 1;
}

static int order_names(const void *a, const void *b)
{
    const unsigned char *x = *(const unsigned char *const *)a, *y = *(const unsigned char *const *)b;
    unsigned c, d;
    do {
        c = character(&x);
        d = character(&y);
    } while (c == d && c < TEXT_END);
    return (c > d) - (c < d);
}

/* Drop the names from `first` on, which are those of one object. 1 if two are equal. */
static int names_close(NameList *names, size_t first)
{
    size_t i;
    int equal = 0;
    if (names->n - first > 1)
        qsort(names->p + first, names->n - first, sizeof(*names->p), order_names);
    for (i = first + 1; !equal && i < names->n; ++i)
        equal = !order_names(names->p + i - 1, names->p + i);
    names->n = first;
    return equal;
}

/* Take the name and the colon of a member. The value starts at *at after JSON_OK. */
static JsonCode member_name(unsigned char **at, const unsigned char *end, NameList *names)
{
    unsigned char *p = text_end(*at, end);
    if (!p)
        return JSON_SYNTAX;
    if (!name_add(names, *at + 1))
        return JSON_MEMORY;
    p = blank_end(p, end);
    if (p == end || *p != ':')
        return JSON_SYNTAX;
    *at = blank_end(p + 1, end);
    return JSON_OK;
}

static JsonCode check_value(unsigned char *p, const unsigned char *end, JsonSlice *value, NameList *names)
{
    unsigned char ends[JSON_DEPTH], *next; /* the bracket that closes each level */
    size_t first[JSON_DEPTH];              /* the count of names before each level */
    unsigned depth = 0;
    int opened, equal = 0;
    JsonCode code;
    value->p = p = blank_end(p, end);
    for (;;) {
        opened = p < end && (*p == '{' || *p == '[');
        if (opened) {
            if (depth == JSON_DEPTH)
                return JSON_SYNTAX;
            ends[depth] = *p++ == '{' ? '}' : ']';
            first[depth++] = names->n;
        } else {
            p = p < end && *p == '"' ? text_end(p, end) : plain_end(p, end);
            if (!p)
                return JSON_SYNTAX;
        }
        while (depth && (next = blank_end(p, end)) < end && *next == ends[depth - 1]) {
            equal |= names_close(names, first[--depth]);
            p = next + 1;
            opened = 0;
        }
        if (!depth)
            break;
        p = next;
        if (!opened) {
            if (p == end || *p != ',')
                return JSON_SYNTAX;
            p = blank_end(p + 1, end);
        }
        code = ends[depth - 1] == '}' ? member_name(&p, end, names) : JSON_OK;
        if (code != JSON_OK)
            return code;
    }
    value->n = (size_t)(p - value->p);
    if (blank_end(p, end) != end)
        return JSON_SYNTAX;
    return equal ? JSON_NAMES : JSON_OK;
}

JsonCode json_check(unsigned char *line, size_t n, JsonSlice *value)
{
    NameList names = {NULL, 0, 0};
    JsonCode code = check_value(line, line + n, value, &names);
    free(names.p);
    return code;
}

/* The end of the value at p, inside an object that passed json_check. */
static unsigned char *value_end(unsigned char *p, const unsigned char *end)
{
    unsigned depth = 0;
    if (*p != '"' && *p != '{' && *p != '[')
        return plain_end(p, end);
    do {
        if (*p == '"') {
            p = string_end(p, end);
        } else {
            depth += *p == '{' || *p == '[';
            depth -= *p == '}' || *p == ']';
            ++p;
        }
    } while (depth);
    return p;
}

unsigned json_members(const JsonSlice *object, const char *const *names, unsigned count, JsonSlice *out)
{
    const unsigned char *end = object->p + object->n;
    unsigned char *p = blank_end(object->p + 1, end);
    JsonSlice name, value;
    unsigned total, i;
    memset(out, 0, count*sizeof(*out));
    for (total = 0; *p != '}'; ++total) {
        name.p = *p == ',' ? blank_end(p + 1, end) : p;
        p = string_end(name.p, end);
        name.n = (size_t)(p - name.p);
        value.p = blank_end(blank_end(p, end) + 1, end);
        p = value_end(value.p, end);
        value.n = (size_t)(p - value.p);
        for (i = 0; i < count; ++i)
            if (json_is(&name, names[i]))
                out[i] = value;
        p = blank_end(p, end);
    }
    return total;
}

int json_is(const JsonSlice *string, const char *ascii)
{
    const unsigned char *p = string->p + 1;
    unsigned c;
    if (*string->p != '"')
        return 0;
    while ((c = character(&p)) == (unsigned char)*ascii && *ascii)
        ++ascii;
    return c == TEXT_END && !*ascii;
}

/* The six bits of a character of the standard alphabet, or 64. */
static unsigned base64_bits(unsigned c)
{
    return c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26
         : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : 64;
}

/* Four characters give at most three bytes, so the output stays behind the input. */
int base64_decode(JsonSlice *string)
{
    const unsigned char *p = string->p + 1;
    unsigned char *out = string->p;
    unsigned word = 0, pads = 0, c;
    size_t n = 0;
    while ((c = character(&p)) != TEXT_END) {
        pads += c == '=';
        c = c == '=' ? 0 : pads ? 64 : base64_bits(c);
        if (c > 63 || pads > 2)
            return 0;
        word = word << 6 | c;
        if (++n % 4 == 0) {
            *out++ = (unsigned char)(word >> 16);
            *out++ = (unsigned char)(word >> 8);
            *out++ = (unsigned char)word;
        }
    }
    if (n % 4 || word & ((1u << 8*pads) - 1))
        return 0;
    string->n = (size_t)(out - string->p) - pads;
    return 1;
}

/* The rest of the time up to END. 0 if the time is over or the clock has a fault. */
static int time_left(const struct timespec *end, struct timespec *left)
{
    if (clock_gettime(CLOCK_MONOTONIC, left))
        return 0;
    left->tv_sec = end->tv_sec - left->tv_sec;
    left->tv_nsec = end->tv_nsec - left->tv_nsec;
    if (left->tv_nsec < 0) {
        left->tv_nsec += 1000000000;
        --left->tv_sec;
    }
    return left->tv_sec >= 0 && (left->tv_sec || left->tv_nsec);
}

/* Ready input hides a pending SIGINT from pselect. So SIGINT is open for one step before
   each pselect, and then the flag is tested. The process can pause after it computes
   the relative timeout. Check the deadline again when the descriptor is ready. */
WaitCode descriptor_wait(int fd, int writes, const struct timespec *end, const sigset_t *open, volatile sig_atomic_t *stop)
{
    struct timespec left;
    sigset_t held;
    fd_set set;
    int n;
    if (fd < 0 || fd >= FD_SETSIZE)
        return WAIT_FAULT;
    do {
        sigprocmask(SIG_SETMASK, open, &held);
        sigprocmask(SIG_SETMASK, &held, NULL);
        if (*stop)
            return WAIT_STOP;
        if (end && !time_left(end, &left))
            return WAIT_TIME;
        memset(&set, 0, sizeof(set));
        FD_SET(fd, &set);
        n = pselect(fd + 1, writes ? NULL : &set, writes ? &set : NULL, NULL, end ? &left : NULL, open);
    } while (!n || (n < 0 && (errno == EINTR || errno == EAGAIN)));
    if (n < 0)
        return WAIT_FAULT;
    return end && !time_left(end, &left) ? WAIT_TIME : WAIT_READY;
}

/* Read the next block. */
static LineCode block_read(LineReader *r, const sigset_t *open, volatile sig_atomic_t *stop)
{
    WaitCode code;
    ssize_t n;
    do {
        code = descriptor_wait(0, 0, NULL, open, stop);
        if (code != WAIT_READY)
            return code == WAIT_STOP ? LINE_STOP : LINE_FAULT;
        n = read(0, r->block, sizeof(r->block));
    } while (n < 0 && (errno == EINTR || errno == EAGAIN));
    if (n <= 0)
        return n ? LINE_FAULT : LINE_END;
    r->at = 0;
    r->have = (size_t)n;
    return LINE_OK;
}

static LineCode line_add(LineReader *r, const unsigned char *p, size_t n)
{
    size_t room = r->room ? r->room : INPUT_BLOCK;
    if (n > r->cap - r->line.n)
        return LINE_LONG;
    while (room < r->line.n + n)
        room *= 2;
    room = room < r->cap ? room : r->cap;
    if (room > r->room) {
        unsigned char *grown = realloc(r->line.p, room);
        if (!grown)
            return LINE_MEMORY;
        r->line.p = grown;
        r->room = room;
    }
    memcpy(r->line.p + r->line.n, p, n);
    r->line.n += n;
    return LINE_OK;
}

/* After LINE_LONG or LINE_MEMORY the rest of the line goes away, up to its LF. The end
   of the input also ends a line that has a byte. */
LineCode line_read(LineReader *r, const sigset_t *open, volatile sig_atomic_t *stop)
{
    LineCode code = LINE_OK, input;
    unsigned char *from, *lf;
    size_t n;
    r->line.n = 0;
    do {
        input = r->at < r->have ? LINE_OK : block_read(r, open, stop);
        if (input != LINE_OK)
            return input == LINE_END && (r->line.n || code != LINE_OK) ? code : input;
        from = r->block + r->at;
        lf = memchr(from, '\n', r->have - r->at);
        n = lf ? (size_t)(lf - from) : r->have - r->at;
        if (code == LINE_OK)
            code = line_add(r, from, n);
        r->at += n + (lf != NULL);
    } while (!lf);
    return code;
}

void line_free(LineReader *r)
{
    free(r->line.p);
    r->line.p = NULL;
    r->line.n = r->room = 0;
}
