#include "syntax.h"

#include <string.h>

typedef struct {
    Lexer lexer;
    Comment **comments;
    Token look[4];
    unsigned count;
} Parser;

/* Report only the first fault, including when a token failed to scan. */
int refuse(File *file, Position at, const char *code,
           const char *message, const char *hint)
{
    if (!file->error.code) {
        file->error.code = code;
        file->error.name = file->current;
        file->error.at = at;
        file->error.message = message;
        file->error.hint = hint;
    }
    return 0;
}

static Slot *slot(Parser *p, Position at)
{
    File *file = p->lexer.file;
    if (file->used == MAX_SLOTS || (file->capacity && file->used == file->capacity)) {
        refuse(file, at, "LIMIT_SIZE", "syntax arena is full",
               "split the file into smaller files");
        return NULL;
    }
    return &file->arena[file->used++];
}

/* Look ahead for a binder or a numeric argument to (Type). Save comments
   once, in source order, including those crossed by lookahead. */
static Token peek(Parser *p, unsigned n)
{
    while (p->count <= n) {
        Token t = lex(&p->lexer);
        if (t.kind == COMMENT) {
            Slot *s = slot(p, t.at);
            if (s) {
                s->comment.token = t;
                *p->comments = &s->comment;
                p->comments = &s->comment.next;
                continue;
            }
            t.kind = BAD;
        }
        p->look[p->count++] = t;
    }
    return p->look[n];
}

static Kind kind(Parser *p)
{
    return peek(p, 0).kind;
}

static Token pop(Parser *p)
{
    Token t = peek(p, 0);
    --p->count;
    if (p->count)
        memmove(p->look, p->look + 1, p->count * sizeof(Token));
    return t;
}

static int eat(Parser *p, Kind k)
{
    if (kind(p) != k)
        return 0;
    pop(p);
    return 1;
}

static int expected(Parser *p, const char *message, const char *hint)
{
    Position at = peek(p, 0).at;
    return refuse(p->lexer.file, at, "PARSE_EXPECT", message, hint);
}

static int need(Parser *p, Kind k, const char *message, const char *hint)
{
    return eat(p, k) || expected(p, message, hint);
}

static int name(Parser *p, Token *out)
{
    if (kind(p) != NAME)
        return expected(p, "expected a name", "use an identifier that is not a keyword");
    *out = pop(p);
    return 1;
}

static int colon(Parser *p)
{
    return need(p, COLON, "expected :", "give a type after the name");
}

static int close_paren(Parser *p)
{
    return need(p, RPAREN, "expected )", "close the parenthesis");
}

static Term *node(Parser *p, Form form, Position at)
{
    Slot *s = slot(p, at);
    if (!s)
        return NULL;
    s->term.form = form;
    s->term.at = at;
    return &s->term;
}

static Term *term(Parser *p, unsigned depth);

static int starts_atom(Kind k)
{
    return k == NAME || k == QUALIFIED || k == NUMBER || k == STRING ||
           k == HASH || k == TYPE || k == INTERVAL || k == REFL || k == LPAREN;
}

/* Zero is the implicit level. The kernel checks the numeric bound. */
static Term *universe(Parser *p, Position at, int allow_level)
{
    Term *t = node(p, UNIVERSE, at);
    if (t && allow_level && kind(p) == NUMBER)
        t->as.number = pop(p).text;
    return t;
}

static Term *atom(Parser *p, unsigned depth)
{
    Term *t;
    Token tok = peek(p, 0);
    if (eat(p, LPAREN)) {
        t = term(p, depth + 1);
        return t && close_paren(p) ? t : NULL;
    }
    if (eat(p, TYPE))
        return universe(p, tok.at, 0);
    if (!starts_atom(tok.kind)) {
        expected(p, "expected an argument", "put a compound argument in parentheses");
        return NULL;
    }
    t = node(p, ATOM, tok.at);
    if (t)
        t->as.atom = pop(p);
    return t;
}

static int table_number(Parser *p, Token *out)
{
    if (kind(p) != NUMBER)
        return expected(p, "expected a table number", "use a decimal numeral");
    *out = pop(p);
    return 1;
}

static int entries(Parser *p, TableEntry **tail, Kind mode, unsigned depth)
{
    if (!need(p, LBRACE, "expected {", "start the entry list"))
        return 0;
    if (eat(p, RBRACE))
        return 1;
    do {
        Slot *s = slot(p, peek(p, 0).at);
        TableEntry *e;
        if (!s)
            return 0;
        e = &s->entry;
        if (mode == SELECT) {
            e->arg = term(p, depth + 1);
            if (!e->arg)
                return 0;
        } else if (mode == OBSERVE) {
            if (!name(p, &e->first) || !(e->arg = atom(p, depth)))
                return 0;
        } else {
            if (!table_number(p, &e->first))
                return 0;
            if (mode == SEE &&
                (!need(p, ARROW, "expected ->", "give an answer and a successor") ||
                 !table_number(p, &e->second)))
                return 0;
        }
        *tail = e;
        tail = &e->next;
    } while (eat(p, COMMA));
    return need(p, RBRACE, "expected }", "close the entry list");
}

static int signature(Parser *p, Term *t, unsigned depth)
{
    Field **tail = &t->as.quotient.fields;
    Kind k = kind(p);
    if (k != CELL && k != COCELL)
        return expected(p, "expected cell or cocell", "give a finite signature");
    t->as.quotient.kind = pop(p).kind;
    if (!need(p, LBRACE, "expected {", "start the field list"))
        return 0;
    if (eat(p, RBRACE))
        return 1;
    do {
        Field *field;
        Slot *s = slot(p, peek(p, 0).at);
        if (!s)
            return 0;
        field = &s->field;
        if (!name(p, &field->name) || !colon(p))
            return 0;
        field->type = term(p, depth + 1);
        if (!field->type)
            return 0;
        if (k == COCELL && field->type->form != FUNCTION && field->type->form != PI)
            return refuse(p->lexer.file, field->name.at, "PARSE_EXPECT",
                          "expected an arrow for a cocell field",
                          "give an observation type A -> B");
        if (eat(p, ASSIGN)) {
            if (k == CELL) {
                if (!need(p, GEN, "expected gen", "give the cell images after gen"))
                    return 0;
            } else if (!need(p, SEE, "expected see", "give the observations after see")) {
                return 0;
            }
            field->mapped = 1;
            if (!entries(p, &field->rows, k == CELL ? GEN : SEE, depth))
                return 0;
        }
        *tail = field;
        tail = &field->next;
    } while (eat(p, COMMA));
    return need(p, RBRACE, "expected }", "close the field list");
}

static Term *quotient(Parser *p, Token start, unsigned depth)
{
    int literal = kind(p) == LPAREN &&
                  (peek(p, 1).kind == CELL || peek(p, 1).kind == COCELL);
    Term *t = node(p, start.kind == QUOT ? QUOTIENT : PRESENT_TERM, start.at);
    if (!t)
        return NULL;
    if ((literal || start.kind == PRESENT) &&
        (!need(p, LPAREN, "expected (", "put the signature in parentheses") ||
         !signature(p, t, depth) || !close_paren(p) ||
         !need(p, BY, "expected by", "give the monoid after by")))
        return NULL;
    t->as.quotient.monoid = atom(p, depth);
    return t->as.quotient.monoid ? t : NULL;
}

static int faces(Parser *p, Term *t, unsigned depth)
{
    Face **tail = &t->as.box.faces;
    if (!need(p, LBRACE, "expected {", "start the face list"))
        return 0;
    if (eat(p, RBRACE))
        return 1;
    do {
        Slot *s = slot(p, peek(p, 0).at);
        Face *f;
        if (!s)
            return 0;
        f = &s->face;
        if (kind(p) != NAME && kind(p) != NUMBER && kind(p) != QUALIFIED &&
            kind(p) != HASH)
            return expected(p, "expected a face dimension", "give a name or an end");
        f->dimension = pop(p);
        if (!need(p, EQUAL, "expected =", "give a face as i = 0 or i = 1"))
            return 0;
        if (kind(p) != NUMBER)
            return expected(p, "expected a face end", "write 0 or 1");
        f->end = pop(p);
        if (!need(p, FAT_ARROW, "expected =>", "give the tube after =>"))
            return 0;
        f->tube = term(p, depth + 1);
        if (!f->tube)
            return 0;
        *tail = f;
        tail = &f->next;
    } while (eat(p, COMMA));
    return need(p, RBRACE, "expected }", "close the face list");
}

static Term *head(Parser *p, unsigned depth)
{
    Token start = peek(p, 0);
    Term *t;
    switch (start.kind) {
    case LPAREN:
        /* Printing Type 0 applied to a number adds these parentheses.
           They disambiguate the head without adding a nesting level. */
        if (peek(p, 1).kind == TYPE && peek(p, 2).kind == RPAREN &&
            peek(p, 3).kind == NUMBER) {
            pop(p);
            start = pop(p);
            pop(p);
            return universe(p, start.at, 0);
        }
        return atom(p, depth);
    case TYPE:
        pop(p);
        return universe(p, start.at, 1);
    case FIN:
        pop(p);
        if (kind(p) != NUMBER) {
            expected(p, "expected a numeral after Fin", "write Fin and a decimal bound");
            return NULL;
        }
        t = node(p, FINITE, start.at);
        if (t)
            t->as.number = pop(p).text;
        return t;
    case PATH:
    case PATHP:
        pop(p);
        t = node(p, start.kind == PATH ? SIMPLE_PATH : DEPENDENT_PATH, start.at);
        if (!t)
            return NULL;
        t->as.path.family = atom(p, depth);
        if (!t->as.path.family)
            return NULL;
        t->as.path.left = atom(p, depth);
        if (!t->as.path.left)
            return NULL;
        t->as.path.right = atom(p, depth);
        return t->as.path.right ? t : NULL;
    case MEET:
    case JOIN:
        pop(p);
        t = node(p, start.kind == MEET ? MEET_TERM : JOIN_TERM, start.at);
        if (!t)
            return NULL;
        t->as.interval.left = atom(p, depth);
        if (!t->as.interval.left)
            return NULL;
        t->as.interval.right = atom(p, depth);
        return t->as.interval.right ? t : NULL;
    case AT:
        pop(p);
        t = node(p, AT_TERM, start.at);
        if (!t || !(t->as.use.path = atom(p, depth)))
            return NULL;
        t->as.use.index = atom(p, depth);
        return t->as.use.index ? t : NULL;
    case TRANSPORT:
        pop(p);
        t = node(p, TRANSPORT_TERM, start.at);
        if (!t || !(t->as.move.family = atom(p, depth)) ||
            !(t->as.move.from = atom(p, depth)) || !(t->as.move.to = atom(p, depth)))
            return NULL;
        t->as.move.value = atom(p, depth);
        return t->as.move.value ? t : NULL;
    case HCOMP:
        pop(p);
        t = node(p, HCOMP_TERM, start.at);
        if (!t || !(t->as.box.type = atom(p, depth)) ||
            !(t->as.box.base = atom(p, depth)))
            return NULL;
        return faces(p, t, depth) ? t : NULL;
    case QUOT:
    case PRESENT:
        pop(p);
        return quotient(p, start, depth);
    case MONOID:
        pop(p);
        t = node(p, MONOID_TERM, start.at);
        if (!t || !table_number(p, &t->as.table.size) ||
            !table_number(p, &t->as.table.identity) ||
            !table_number(p, &t->as.table.depth) ||
            !entries(p, &t->as.table.rows, MONOID, depth))
            return NULL;
        return t;
    case PUSH:
        pop(p);
        t = node(p, PUSH_TERM, start.at);
        if (!t || !name(p, &t->as.operation.name) ||
            !(t->as.operation.arg = atom(p, depth)) ||
            !(t->as.operation.target = atom(p, depth)))
            return NULL;
        return t;
    case OBSERVE:
    case SELECT:
        pop(p);
        t = node(p, start.kind == SELECT ? SELECT_TERM : OBSERVE_TERM, start.at);
        if (!t || !(t->as.operation.target = atom(p, depth)) ||
            !entries(p, &t->as.operation.entries, start.kind, depth))
            return NULL;
        return t;
    default:
        if (starts_atom(start.kind))
            return atom(p, depth);
        expected(p, "expected a term", "give a name, literal or compound term");
        return NULL;
    }
}

/* A flat argument list keeps both parsing and printing a long application
   iterative. Parentheses around the function do not add another list. */
static Term *application(Parser *p, unsigned depth)
{
    Term *t = head(p, depth);
    if (!t || !starts_atom(kind(p)))
        return t;
    if (t->form != APPLY) {
        Term *fn = t;
        t = node(p, APPLY, fn->at);
        if (!t)
            return NULL;
        t->as.app.head = fn;
    }
    while (starts_atom(kind(p))) {
        Slot *s = slot(p, peek(p, 0).at);
        if (!s)
            return NULL;
        s->arg.term = atom(p, depth);
        if (!s->arg.term)
            return NULL;
        if (t->as.app.last)
            t->as.app.last->next = &s->arg;
        else
            t->as.app.first = &s->arg;
        t->as.app.last = &s->arg;
    }
    return t;
}

static Term *binder(Parser *p, Form form, Position at, unsigned depth)
{
    Token var;
    Term *t = node(p, form, at);
    if (!t || !need(p, LPAREN, "expected (", "write a binder as (x : A)") ||
        !name(p, &var) || !colon(p))
        return NULL;
    t->as.binder.name = var.text;
    t->as.binder.domain = term(p, depth + 1);
    if (!t->as.binder.domain || !close_paren(p))
        return NULL;
    if (form == LAMBDA || form == LINE_TERM) {
        const char *hint = form == LINE_TERM ? "give the path body after =>"
                                             : "give the function body after =>";
        if (!need(p, FAT_ARROW, "expected =>", hint))
            return NULL;
    } else if (!need(p, ARROW, "expected ->", "give the result type after ->")) {
        return NULL;
    }
    t->as.binder.body = term(p, depth + 1);
    return t->as.binder.body ? t : NULL;
}

static Term *local(Parser *p, Position at, unsigned depth)
{
    Token var;
    Term *t = node(p, LET_TERM, at);
    if (!t || !name(p, &var) || !colon(p))
        return NULL;
    t->as.local.name = var.text;
    t->as.local.type = term(p, depth + 1);
    if (!t->as.local.type || !need(p, ASSIGN, "expected :=", "give a body after :="))
        return NULL;
    t->as.local.value = term(p, depth + 1);
    if (!t->as.local.value ||
        !need(p, IN, "expected in", "give the body of the local definition"))
        return NULL;
    t->as.local.body = term(p, depth + 1);
    return t->as.local.body ? t : NULL;
}

static Term *term(Parser *p, unsigned depth)
{
    Token start = peek(p, 0);
    Term *domain, *t;
    if (depth > MAX_DEPTH) {
        refuse(p->lexer.file, start.at, "PARSE_DEPTH",
               "term nesting exceeds 128 levels", "split the term into smaller definitions");
        return NULL;
    }
    if (eat(p, FUN))
        return binder(p, LAMBDA, start.at, depth);
    if (eat(p, LINE))
        return binder(p, LINE_TERM, start.at, depth);
    if (eat(p, LET))
        return local(p, start.at, depth);
    if (start.kind == LPAREN && peek(p, 1).kind == NAME && peek(p, 2).kind == COLON)
        return binder(p, PI, start.at, depth);

    domain = application(p, depth);
    if (!domain || !eat(p, ARROW))
        return domain;
    t = node(p, FUNCTION, start.at);
    if (!t)
        return NULL;
    t->as.binder.domain = domain;
    t->as.binder.body = term(p, depth + 1);
    return t->as.binder.body ? t : NULL;
}

static int import_item(Parser *p, Item *item)
{
    Token src = peek(p, 0);
    Token alias;
    Selection **tail = &item->as.import.names;
    item->as.import.source = src;
    switch (src.kind) {
    case NAME:
    case QUALIFIED:
        pop(p);
        return 1;
    case HASH:
        pop(p);
        if (!need(p, AS, "expected as", "write import #HASH as name") ||
            !name(p, &alias))
            return 0;
        item->name = alias.text;
        return 1;
    case STRING:
        if (src.text.len == 2)
            return expected(p, "empty import path", "give the path of a Kiln file");
        pop(p);
        if (!eat(p, LPAREN))
            return 1;
        do {
            Slot *s = slot(p, peek(p, 0).at);
            if (!s || !name(p, &s->selection.name))
                return 0;
            *tail = &s->selection;
            tail = &s->selection.next;
        } while (eat(p, COMMA));
        return close_paren(p);
    default:
        return expected(p, "expected an import source", "give a path, module or hash");
    }
}

static int declaration(Parser *p, Item *item)
{
    Token id;
    if (!name(p, &id))
        return 0;
    item->name = id.text;
    p->lexer.file->current = id.text;
    if (item->start.kind != TEST) {
        if (!colon(p))
            return 0;
        item->as.decl.type = term(p, 1);
        if (!item->as.decl.type)
            return 0;
    }
    if (!need(p, ASSIGN, "expected :=", "give a body after :="))
        return 0;
    item->as.decl.body = term(p, 1);
    return item->as.decl.body != NULL;
}

int parse(File *file)
{
    Parser p = {0};
    Item **tail = &file->items;
    int declarations = 0;
    p.lexer.file = file;
    p.lexer.at.line = p.lexer.at.col = 1;
    p.comments = &file->comments;
    for (;;) {
        Token start = peek(&p, 0);
        Slot *s;
        Item *item;
        switch (start.kind) {
        case END:
            return !file->error.code;
        case BAD:
            return 0;
        case IMPORT:
            if (declarations)
                return refuse(file, start.at, "IMPORT_ORDER", "import after a declaration",
                              "move all imports before the first declaration");
            break;
        case DEF:
        case LAW:
        case TEST:
        case CONTRACT:
        case RULE:
        case TARGET:
        case TOOL:
        case PROVE:
            declarations = 1;
            break;
        default:
            return expected(&p, "expected an item",
                            "start with import, def, law, test or contract");
        }
        s = slot(&p, start.at);
        if (!s)
            return 0;
        item = &s->item;
        item->start = pop(&p);
        if (start.kind == IMPORT) {
            if (!import_item(&p, item))
                return 0;
        } else if (!declaration(&p, item)) {
            return 0;
        }
        *tail = item;
        tail = &item->next;
        ++file->parsed;
        file->current = (Text){0};
    }
}
