/* A strict JSON reader for the files of docs/EXPORT.md. It reads one document
   of at most 256 KiB and shares no code with src.
   Usage: s_read(DOC, BYTES, COUNT) gives the top value, or NULL with a text in
   DOC->error. The values stay in DOC until the next s_read.
   It is stricter than JSON:
   - Only a line feed can be between two tokens or after the last one. A space
     or a tab cannot.
   - Each other byte is printable ASCII.
   - The only escapes are a backslash before a quote or a backslash.
   - A number is a decimal integer from 0 to 999999999999999999 with no sign
     and no leading zero.
   - A key occurs one time in an object.
   - At most 16 arrays and objects are open at one time. */
#ifndef KILN_TEST_S11_STRICT_H
#define KILN_TEST_S11_STRICT_H

#include <stddef.h>
#include <string.h>

/* Two values have at least one byte between them, thus S_VALUES is enough. */
enum { S_BYTES = 262144, S_DEPTH = 16, S_DIGITS = 18, S_VALUES = S_BYTES / 2 + 1 };

typedef enum { S_NULL, S_BOOL, S_NUMBER, S_STRING, S_ARRAY, S_OBJECT } SKind;

/* key is NULL if the value is not in an object. text is the string without
   its escapes, or "". number is the number, 1 for true, or the count of the
   values in an array or object. */
typedef struct SNode {
    SKind kind;
    const char *key, *text;
    unsigned long long number;
    const struct SNode *child, *next;
} SNode;

typedef struct {
    const char *at, *end, *error;
    size_t used, filled;
    SNode nodes[S_VALUES];
    char text[S_BYTES + 1];
} SDoc;

static const SNode *s_value(SDoc *d, const char *key, unsigned depth);

static const void *s_fail(SDoc *d, const char *error)
{
    if (!d->error)
        d->error = error;
    return NULL;
}

/* The next byte, or -1 at the end. */
static int s_peek(const SDoc *d)
{
    return d->at < d->end ? (unsigned char)*d->at : -1;
}

static void s_gap(SDoc *d)
{
    while (s_peek(d) == '\n')
        ++d->at;
}

static int s_take(SDoc *d, char c)
{
    int same = s_peek(d) == c;
    d->at += same;
    return same;
}

static int s_word(SDoc *d, const char *word)
{
    size_t n = strlen(word);
    int same = (size_t)(d->end - d->at) >= n && !memcmp(d->at, word, n);
    d->at += same ? n : 0;
    return same;
}

/* Each string needs its bytes and one zero. The two quotes of the source are
   more than this, thus text has space for all strings of a document. */
static const char *s_string(SDoc *d)
{
    char *start = d->text + d->filled;
    int c;
    if (!s_take(d, '"'))
        return s_fail(d, "a string must start with a quote");
    while ((c = s_peek(d)) != '"') {
        if (c < 0x20 || c > 0x7e)
            return s_fail(d, "a string has a byte that is not printable ASCII, or no end");
        ++d->at;
        if (c == '\\') {
            c = s_peek(d);
            if (c != '"' && c != '\\')
                return s_fail(d, "unknown escape");
            ++d->at;
        }
        d->text[d->filled++] = (char)c;
    }
    ++d->at;
    d->text[d->filled++] = 0;
    return start;
}

static int s_digit(const SDoc *d)
{
    int c = s_peek(d);
    return c >= '0' && c <= '9';
}

static int s_number(SDoc *d, unsigned long long *number)
{
    const char *start = d->at;
    *number = 0;
    while (s_digit(d) && d->at - start < S_DIGITS)
        *number = *number * 10 + (unsigned long long)(*d->at++ - '0');
    if (d->at == start)
        return s_fail(d, "unknown value") != NULL;
    if (*start == '0' && d->at - start > 1)
        return s_fail(d, "leading zero") != NULL;
    if (s_digit(d))
        return s_fail(d, "a number is too large") != NULL;
    return 1;
}

static int s_repeated(const SNode *n, const char *key)
{
    while (n && strcmp(n->key, key))
        n = n->next;
    return n != NULL;
}

/* The values of an array or object after its first byte. close is its last
   byte. */
static int s_inside(SDoc *d, SNode *top, char close, unsigned depth)
{
    const SNode **last = &top->child;
    s_gap(d);
    if (s_take(d, close))
        return 1;
    do {
        const char *key = NULL;
        s_gap(d);
        if (close == '}') {
            key = s_string(d);
            if (!key)
                return 0;
            if (s_repeated(top->child, key))
                return s_fail(d, "repeated key") != NULL;
            s_gap(d);
            if (!s_take(d, ':'))
                return s_fail(d, "a key must have a colon after it") != NULL;
            s_gap(d);
        }
        *last = s_value(d, key, depth);
        if (!*last)
            return 0;
        /* The nodes are in DOC, which is not const. */
        last = &d->nodes[*last - d->nodes].next;
        ++top->number;
        s_gap(d);
    } while (s_take(d, ','));
    return s_take(d, close) || s_fail(d, "a comma or the end of a list is missing") != NULL;
}

static const SNode *s_value(SDoc *d, const char *key, unsigned depth)
{
    int c = s_peek(d), ok;
    SNode *n;
    if (d->used == S_VALUES)
        return s_fail(d, "too many values");
    n = &d->nodes[d->used++];
    memset(n, 0, sizeof(*n));
    n->key = key;
    n->text = "";
    if (c == '{' || c == '[') {
        if (depth == S_DEPTH)
            return s_fail(d, "too deep");
        ++d->at;
        n->kind = c == '{' ? S_OBJECT : S_ARRAY;
        ok = s_inside(d, n, c == '{' ? '}' : ']', depth + 1);
    } else if (c == '"') {
        n->kind = S_STRING;
        n->text = s_string(d);
        ok = n->text != NULL;
    } else if (s_word(d, "true")) {
        n->kind = S_BOOL;
        n->number = 1;
        ok = 1;
    } else if (s_word(d, "false")) {
        n->kind = S_BOOL;
        ok = 1;
    } else if (s_word(d, "null")) {
        ok = 1;
    } else {
        n->kind = S_NUMBER;
        ok = s_number(d, &n->number);
    }
    return ok ? n : NULL;
}

static const SNode *s_read(SDoc *d, const char *data, size_t n)
{
    const SNode *top;
    d->at = data;
    d->end = data + n;
    d->error = NULL;
    d->used = d->filled = 0;
    if (n > S_BYTES)
        return s_fail(d, "more than 256 KiB");
    top = s_value(d, NULL, 0);
    s_gap(d);
    if (top && d->at != d->end)
        return s_fail(d, "text after the document");
    return top;
}

#endif
