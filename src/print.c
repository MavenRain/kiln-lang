#include "syntax.h"

#include <string.h>

typedef struct {
    File *file;
    char *data;
    size_t len;
    Position start;
} Printer;

typedef enum { WHOLE, HEAD, ARGUMENT } Context;

static void write_text(Printer *p, Text text)
{
    if (p->file->error.code || !text.len)
        return;
    if (text.len > MAX_BYTES - p->len) {
        refuse(p->file, p->start, "LIMIT_SIZE", "canonical text exceeds 1048576 bytes",
               "split the file into smaller files");
        return;
    }
    memcpy(p->data + p->len, text.data, text.len);
    p->len += text.len;
}

static void put(Printer *p, const char *s)
{
    Text text = {s, strlen(s)};
    write_text(p, text);
}

static Text decimal(Text n)
{
    while (n.len > 1 && *n.data == '0') {
        ++n.data;
        --n.len;
    }
    return n;
}

static void token(Printer *p, Token tok)
{
    if (tok.kind == HASH) {
        char hash[65];
        size_t i;
        Text text = {hash, sizeof(hash)};
        for (i = 0; i < sizeof(hash); ++i) {
            char c = tok.text.data[i];
            hash[i] = c >= 'A' && c <= 'F' ? c - 'A' + 'a' : c;
        }
        write_text(p, text);
    } else {
        write_text(p, tok.kind == NUMBER ? decimal(tok.text) : tok.text);
    }
}

static int level_zero(const Term *t)
{
    Text n = decimal(t->as.number);
    return !n.len || n.data[0] == '0';
}

static int group(const Term *t, Context context)
{
    if (context == WHOLE)
        return 0;
    if (t->form == LAMBDA || t->form == PI || t->form == FUNCTION ||
        t->form == LINE_TERM || t->form == LET_TERM)
        return 1;
    if (t->form == ATOM || (t->form == UNIVERSE && level_zero(t)))
        return 0;
    return context == ARGUMENT;
}

static void term(Printer *p, const Term *t, Context context);

static void argument(Printer *p, const Term *t)
{
    put(p, " ");
    term(p, t, ARGUMENT);
}

static void application(Printer *p, const Term *t)
{
    const Term *head = t->as.app.head;
    const Arg *a = t->as.app.first;
    /* A bare Type followed by a number would consume the argument. */
    if (head->form == UNIVERSE && level_zero(head) &&
        a->term->form == ATOM && a->term->as.atom.kind == NUMBER)
        put(p, "(Type)");
    else
        term(p, head, HEAD);
    for (; a; a = a->next)
        argument(p, a->term);
}

static void entries(Printer *p, const TableEntry *e, Kind mode)
{
    put(p, " {");
    for (; e; e = e->next) {
        if (mode == SELECT) {
            term(p, e->arg, WHOLE);
        } else {
            token(p, e->first);
            if (mode == OBSERVE)
                argument(p, e->arg);
            if (mode == SEE) {
                put(p, " -> ");
                token(p, e->second);
            }
        }
        if (e->next)
            put(p, ", ");
    }
    put(p, "}");
}

static void quotient(Printer *p, const Term *t)
{
    const Field *f;
    Kind k = t->as.quotient.kind;
    put(p, t->form == PRESENT_TERM ? "present" : "quot");
    if (!k) {
        argument(p, t->as.quotient.monoid);
        return;
    }
    put(p, k == CELL ? " (cell {" : " (cocell {");
    for (f = t->as.quotient.fields; f; f = f->next) {
        token(p, f->name);
        put(p, " : ");
        term(p, f->type, WHOLE);
        if (f->mapped) {
            put(p, k == CELL ? " := gen" : " := see");
            entries(p, f->rows, k == CELL ? GEN : SEE);
        }
        if (f->next)
            put(p, ", ");
    }
    put(p, "}) by");
    argument(p, t->as.quotient.monoid);
}

static void composition(Printer *p, const Term *t)
{
    const Face *f;
    put(p, "hcomp");
    argument(p, t->as.box.type);
    argument(p, t->as.box.base);
    put(p, " {");
    for (f = t->as.box.faces; f; f = f->next) {
        token(p, f->dimension);
        put(p, " = ");
        token(p, f->end);
        put(p, " => ");
        term(p, f->tube, WHOLE);
        if (f->next)
            put(p, ", ");
    }
    put(p, "}");
}

static void term(Printer *p, const Term *t, Context context)
{
    int parens = group(t, context);
    if (parens)
        put(p, "(");
    switch (t->form) {
    case ATOM:
        token(p, t->as.atom);
        break;
    case UNIVERSE:
        put(p, "Type");
        if (!level_zero(t)) {
            put(p, " ");
            write_text(p, decimal(t->as.number));
        }
        break;
    case FINITE:
        put(p, "Fin ");
        write_text(p, decimal(t->as.number));
        break;
    case APPLY:
        application(p, t);
        break;
    case LAMBDA:
    case LINE_TERM:
    case PI:
        put(p, t->form == PI ? "(" : t->form == LAMBDA ? "fun (" : "line (");
        write_text(p, t->as.binder.name);
        put(p, " : ");
        term(p, t->as.binder.domain, WHOLE);
        put(p, t->form == PI ? ") -> " : ") => ");
        term(p, t->as.binder.body, WHOLE);
        break;
    case LET_TERM:
        put(p, "let ");
        write_text(p, t->as.local.name);
        put(p, " : ");
        term(p, t->as.local.type, WHOLE);
        put(p, " := ");
        term(p, t->as.local.value, WHOLE);
        put(p, " in ");
        term(p, t->as.local.body, WHOLE);
        break;
    case FUNCTION:
        term(p, t->as.binder.domain, HEAD);
        put(p, " -> ");
        term(p, t->as.binder.body, WHOLE);
        break;
    case SIMPLE_PATH:
    case DEPENDENT_PATH:
        put(p, t->form == SIMPLE_PATH ? "Path" : "PathP");
        argument(p, t->as.path.family);
        argument(p, t->as.path.left);
        argument(p, t->as.path.right);
        break;
    case MEET_TERM:
    case JOIN_TERM:
        put(p, t->form == MEET_TERM ? "meet" : "join");
        argument(p, t->as.interval.left);
        argument(p, t->as.interval.right);
        break;
    case AT_TERM:
        put(p, "at");
        argument(p, t->as.use.path);
        argument(p, t->as.use.index);
        break;
    case TRANSPORT_TERM:
        put(p, "transport");
        argument(p, t->as.move.family);
        argument(p, t->as.move.from);
        argument(p, t->as.move.to);
        argument(p, t->as.move.value);
        break;
    case HCOMP_TERM:
        composition(p, t);
        break;
    case PRESENT_TERM:
    case QUOTIENT:
        quotient(p, t);
        break;
    case MONOID_TERM:
        put(p, "monoid ");
        token(p, t->as.table.size);
        put(p, " ");
        token(p, t->as.table.identity);
        put(p, " ");
        token(p, t->as.table.depth);
        entries(p, t->as.table.rows, MONOID);
        break;
    case PUSH_TERM:
        put(p, "push ");
        token(p, t->as.operation.name);
        argument(p, t->as.operation.arg);
        argument(p, t->as.operation.target);
        break;
    case SELECT_TERM:
    case OBSERVE_TERM:
        put(p, t->form == SELECT_TERM ? "select" : "observe");
        argument(p, t->as.operation.target);
        entries(p, t->as.operation.entries, t->form == SELECT_TERM ? SELECT : OBSERVE);
        break;
    }
    if (parens)
        put(p, ")");
}

static void item(Printer *p, const Item *i, Text *type)
{
    token(p, i->start);
    put(p, " ");
    if (i->start.kind == IMPORT) {
        const Selection *s = i->as.import.names;
        token(p, i->as.import.source);
        if (i->as.import.source.kind == HASH) {
            put(p, " as ");
            write_text(p, i->name);
        } else if (s) {
            put(p, " (");
            for (; s; s = s->next) {
                token(p, s->name);
                if (s->next)
                    put(p, ", ");
            }
            put(p, ")");
        }
    } else {
        write_text(p, i->name);
        if (i->as.decl.type) {
            size_t begin;
            put(p, " : ");
            begin = p->len;
            term(p, i->as.decl.type, WHOLE);
            if (type)
                *type = (Text){p->data + begin, p->len - begin};
        }
        put(p, " := ");
        term(p, i->as.decl.body, WHOLE);
    }
    put(p, "\n");
}

int print_resolved(File *file, const Item *decl, char *out, size_t *len, Text *type)
{
    Printer p = {0};
    Item copy = *decl;
    copy.name = (Text){"_", 1};
    *type = (Text){"Bool", 4};
    p.file = file;
    p.start = decl->start.at;
    p.data = out;
    item(&p, &copy, type);
    *len = p.len;
    return !file->error.code;
}

static void comment(Printer *p, const Comment *c)
{
    Text text = c->token.text;
    while (text.len && (text.data[text.len - 1] == ' ' || text.data[text.len - 1] == '\t'))
        --text.len;
    write_text(p, text);
    put(p, "\n");
}

/* Both lists point into one source. Merge by start byte to attach each
   comment to the next item, or to the end if there is no next item. */
int print_file(File *file, char *buffer, size_t *length)
{
    Printer p = {0};
    const Item *i = file->items;
    const Comment *c = file->comments;
    p.file = file;
    p.data = buffer;
    while (i || c) {
        if (c && (!i || c->token.text.data < i->start.text.data)) {
            p.start = c->token.at;
            comment(&p, c);
            c = c->next;
        } else {
            p.start = i->start.at;
            if (i->start.kind != IMPORT)
                file->current = i->name;
            item(&p, i, NULL);
            file->current = (Text){0};
            i = i->next;
        }
        if (file->error.code)
            return 0;
    }
    *length = p.len;
    return 1;
}
