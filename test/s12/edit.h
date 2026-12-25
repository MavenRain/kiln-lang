/* The edit notation of the fixtures. One space is between two words, and
   " ; " is between two edits. All offsets are offsets in the base.

     SET off len OLD -> NEW    replace bytes, OLD must be there
     CUT off len               remove bytes
     INS off NEW               put bytes before the byte at off
     ADD NEW                   put bytes after the last byte
     END n                     keep only the first n bytes
     SWAP a b len              exchange two blocks that are not equal
     XOR off XX                change bits of one byte
     SEAL                      calculate the last 32 bytes again

   OLD and NEW are one or more values: hex text, XX*N or a symbol. An edit
   that changes nothing, or that touches a byte two times, is a fault. */
#ifndef KILN_S12_EDIT_H
#define KILN_S12_EDIT_H

#include "harness.h"

enum { EDIT_TEXT = 512, EDIT_WORDS = 64, EDIT_INSERTS = 4 };

typedef struct {
    const char *name;
    unsigned char bytes[32];
} Symbol;

typedef struct {
    const Symbol *list;
    unsigned count;
} Symbols;

typedef struct {
    char text[EDIT_TEXT];
    char *word[EDIT_WORDS];
    unsigned count, at;
} Words;

typedef struct {
    const Blob *base;
    unsigned char *work; /* the base with its replaced bytes */
    unsigned char *mark; /* 0 not touched, 1 replaced, 2 removed */
    size_t limit;
    size_t place[EDIT_INSERTS];
    Blob insert[EDIT_INSERTS];
    unsigned inserts;
    Blob tail;
    int seal;
} Draft;

typedef enum {
    OP_SET, OP_CUT, OP_INS, OP_ADD, OP_END, OP_SWAP, OP_XOR, OP_SEAL, OP_NONE
} EditOp;

static EditOp edit_op(const char *word)
{
    static const char *const names[OP_NONE] = {"SET", "CUT", "INS", "ADD", "END", "SWAP", "XOR", "SEAL"};
    unsigned i;
    for (i = 0; i < OP_NONE && strcmp(names[i], word); ++i) {
    }
    return (EditOp)i;
}

static int words_split(Words *w, const char *text)
{
    char *rest = NULL, *next;
    memset(w, 0, sizeof(*w));
    if (strlen(text) >= sizeof(w->text))
        return setup_fault("edit too long", text);
    strcpy(w->text, text);
    for (next = strtok_r(w->text, " ", &rest); next; next = strtok_r(NULL, " ", &rest)) {
        if (w->count == EDIT_WORDS)
            return setup_fault("too many words", text);
        w->word[w->count++] = next;
    }
    return 1;
}

static const char *word_peek(const Words *w)
{
    return w->at < w->count ? w->word[w->at] : "";
}

static int word_take(Words *w, const char *want)
{
    if (strcmp(word_peek(w), want))
        return setup_fault("missing word", want);
    ++w->at;
    return 1;
}

static int decimal(const char *s, size_t *out)
{
    size_t v = 0, i;
    for (i = 0; s[i] >= '0' && s[i] <= '9' && v <= S12_FILE_CAP; ++i)
        v = v*10 + (size_t)(s[i] - '0');
    if (!i || s[i] || v > S12_FILE_CAP)
        return setup_fault("not a number", s);
    *out = v;
    return 1;
}

static int number(Words *w, size_t *out)
{
    if (!decimal(word_peek(w), out))
        return 0;
    ++w->at;
    return 1;
}

static int value_add(const char *word, const Symbols *known, Blob *out)
{
    size_t n = strlen(word), times = 0, i;
    for (i = 0; i < known->count; ++i)
        if (!strcmp(known->list[i].name, word))
            return blob_add(out, known->list[i].bytes, 32);
    if (n < 2 || hex_digit(word[0]) > 15 || hex_digit(word[1]) > 15)
        return setup_fault("not a value", word);
    if (word[2] == '*')
        return decimal(word + 3, &times)
            && (times || setup_fault("empty repetition", word))
            && blob_fill(out, hex_digit(word[0])*16 + hex_digit(word[1]), times);
    if (n % 2)
        return setup_fault("odd hex text", word);
    for (i = 0; i < n; i += 2) {
        unsigned high = hex_digit(word[i]), low = hex_digit(word[i + 1]);
        if (high > 15 || low > 15)
            return setup_fault("not a value", word);
        if (!blob_fill(out, high*16 + low, 1))
            return 0;
    }
    return 1;
}

/* Take values up to an arrow, a semicolon or the end. */
static int values(Words *w, const Symbols *known, Blob *out)
{
    unsigned from = w->at;
    int ok = 1;
    while (ok && w->at < w->count && strcmp(word_peek(w), "->") && strcmp(word_peek(w), ";"))
        ok = value_add(w->word[w->at++], known, out);
    return ok && w->at > from ? 1 : setup_fault("value expected", "edit");
}

/* Reserve a range of the base. No two edits can touch one byte. */
static int claim(Draft *d, size_t off, size_t len, unsigned char mark)
{
    size_t i;
    if (!len || off > d->base->n || len > d->base->n - off)
        return setup_fault("range not in the base", "edit");
    for (i = off; i < off + len; ++i)
        if (d->mark[i])
            return setup_fault("range touched two times", "edit");
    memset(d->mark + off, mark, len);
    return 1;
}

static int edit_set(Words *w, const Symbols *known, Draft *d)
{
    Blob old = {NULL, 0}, new = {NULL, 0};
    size_t off = 0, len = 0;
    int ok = number(w, &off) && number(w, &len) && values(w, known, &old)
        && word_take(w, "->") && values(w, known, &new) && claim(d, off, len, 1);
    if (ok && (old.n != len || new.n != len || blob_same(&old, &new)))
        ok = setup_fault("wrong size or no change", "SET");
    if (ok && memcmp(d->base->p + off, old.p, len))
        ok = setup_fault("the old bytes are not there", "SET");
    if (ok)
        memcpy(d->work + off, new.p, len);
    blob_free(&old);
    blob_free(&new);
    return ok;
}

static int edit_insert(Words *w, const Symbols *known, Draft *d)
{
    size_t off = 0;
    if (!number(w, &off))
        return 0;
    if (off > d->base->n || d->inserts == EDIT_INSERTS)
        return setup_fault("bad place", "INS");
    d->place[d->inserts] = off;
    return values(w, known, &d->insert[d->inserts++]);
}

static int edit_end(Words *w, Draft *d)
{
    size_t n = 0;
    if (!number(w, &n))
        return 0;
    if (n >= d->limit)
        return setup_fault("nothing to remove", "END");
    if (!claim(d, n, d->limit - n, 2))
        return 0;
    d->limit = n;
    return 1;
}

static int edit_swap(Words *w, Draft *d)
{
    size_t a = 0, b = 0, len = 0;
    if (!number(w, &a) || !number(w, &b) || !number(w, &len) || !claim(d, a, len, 1)
        || !claim(d, b, len, 1))
        return 0;
    if (!memcmp(d->base->p + a, d->base->p + b, len))
        return setup_fault("the blocks are equal", "SWAP");
    memcpy(d->work + a, d->base->p + b, len);
    memcpy(d->work + b, d->base->p + a, len);
    return 1;
}

static int edit_xor(Words *w, const Symbols *known, Draft *d)
{
    Blob mask = {NULL, 0};
    size_t off = 0;
    int ok = number(w, &off) && values(w, known, &mask) && claim(d, off, 1, 1);
    if (ok && (mask.n != 1 || !mask.p[0]))
        ok = setup_fault("bad mask", "XOR");
    if (ok)
        d->work[off] ^= mask.p[0];
    blob_free(&mask);
    return ok;
}

static int sealed(const Blob *b)
{
    unsigned char digest[32];
    if (b->n <= 32)
        return 0;
    digest_of(b->p, b->n - 32, digest);
    return !memcmp(b->p + b->n - 32, digest, 32);
}

static int edit_one(Words *w, const Symbols *known, Draft *d)
{
    EditOp op = edit_op(word_peek(w));
    size_t off = 0, len = 0;
    ++w->at;
    switch (op) {
    case OP_SET:
        return edit_set(w, known, d);
    case OP_CUT:
        return number(w, &off) && number(w, &len) && claim(d, off, len, 2);
    case OP_INS:
        return edit_insert(w, known, d);
    case OP_ADD:
        return values(w, known, &d->tail);
    case OP_END:
        return edit_end(w, d);
    case OP_SWAP:
        return edit_swap(w, d);
    case OP_XOR:
        return edit_xor(w, known, d);
    case OP_SEAL:
        if (!sealed(d->base))
            return setup_fault("the base has a wrong last field", "SEAL");
        d->seal = 1;
        return claim(d, d->base->n - 32, 32, 1);
    case OP_NONE:
        return setup_fault("unknown edit", "edit");
    }
    return 0;
}

static int draft_write(const Draft *d, Blob *out)
{
    size_t i, last = d->seal ? d->base->n - 32 : d->limit;
    unsigned k;
    int ok;
    /* Check placement after all edits so their order cannot hide a conflict. */
    for (k = 0; k < d->inserts; ++k)
        if (d->place[k] > last)
            return setup_fault("insertion past the end or inside the last field", "INS");
    if (d->seal && d->tail.n)
        return setup_fault("bytes after the last field", "SEAL");
    ok = blob_add(out, "", 0);
    for (i = 0; ok && i <= d->limit; ++i) {
        for (k = 0; ok && k < d->inserts; ++k)
            if (d->place[k] == i)
                ok = blob_add(out, d->insert[k].p, d->insert[k].n);
        if (ok && i < d->limit && d->mark[i] != 2)
            ok = blob_add(out, d->work + i, 1);
    }
    ok = ok && blob_add(out, d->tail.p, d->tail.n);
    if (ok && d->seal) {
        ok = out->n > 32 ? 1 : setup_fault("no last field", "SEAL");
        if (ok)
            digest_of(out->p, out->n - 32, out->p + out->n - 32);
    }
    return ok;
}

/* Put base with its edits into out. An empty text is a copy. */
static int edit_apply(const Blob *base, const char *text, const Symbols *known, Blob *out)
{
    Words w;
    Draft d;
    unsigned i;
    int ok = words_split(&w, text);
    memset(&d, 0, sizeof(d));
    d.base = base;
    d.limit = base->n;
    d.work = malloc(base->n + 1);
    d.mark = calloc(base->n + 1, 1);
    ok = ok && d.work && d.mark;
    if (ok)
        memcpy(d.work, base->p, base->n);
    while (ok && w.at < w.count) {
        ok = edit_one(&w, known, &d);
        if (ok && w.at < w.count)
            ok = word_take(&w, ";") && (w.at < w.count ? 1 : setup_fault("edit expected", text));
    }
    ok = ok && draft_write(&d, out);
    if (ok && w.count && blob_same(base, out))
        ok = setup_fault("no change", text);
    for (i = 0; i < d.inserts; ++i)
        blob_free(&d.insert[i]);
    blob_free(&d.tail);
    free(d.work);
    free(d.mark);
    return ok ? 1 : setup_fault("edit refused", text);
}

#endif
