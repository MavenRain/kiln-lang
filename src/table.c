#include "finite.h"

#include <string.h>

enum { STATES = TABLE_BOUND * TABLE_BOUND };

static Schema *field_type(Kernel *k, Scope *s, Term *t, Position at)
{
    Judgement j = formation(k, s, t);
    Schema *p = schema_of(eval(k, j.code, environment(s)));
    if (!p || width(k, p) > ALPHABET_BOUND)
        fault(k, at, "FIELD_TYPE", "unsupported finite alphabet",
              "use a finite indexed alphabet within the table bound");
    return p;
}

static Column *find_field(Kernel *k, Column *p, Text name)
{
    for (; p; p = p->rest) {
        spend(k);
        if (text_same(p->name, name))
            return p;
    }
    return NULL;
}

int same_fields(Kernel *k, Column *p, Column *q)
{
    while (p != q) {
        unsigned i;
        spend(k);
        if (!p || !q || !text_same(p->name, q->name) || p->length != q->length ||
            !same_schema(k, p->domain, q->domain) || !same_schema(k, p->range, q->range) ||
            !!p->next != !!q->next)
            return 0;
        for (i = 0; i < p->length; ++i) {
            spend(k);
            if (p->output[i] != q->output[i] || (p->next && p->next[i] != q->next[i]))
                return 0;
        }
        p = p->rest;
        q = q->rest;
    }
    return 1;
}

static Column *read_field(Kernel *k, Scope *s, Schema *p, Field *f)
{
    Monoid *m = p->monoid;
    Column *col = finite_space(k, sizeof(Column));
    Position at = f->name.at;
    TableEntry *e = f->rows;
    unsigned i, size;
    int co = p->shape == COCELLS;
    col->name = f->name.text;
    if (co) {
        if (f->type->form != FUNCTION)
            fault(k, at, "FIELD_TYPE", "dependent observation is not supported",
                  "use a fixed arrow A -> B");
        col->domain = field_type(k, s, f->type->as.binder.domain, at);
        col->range = field_type(k, s, f->type->as.binder.body, at);
        size = width(k, col->range);
    } else {
        col->domain = field_type(k, s, f->type, at);
        col->range = carrier(k, m);
        size = m->size;
    }
    col->width = width(k, col->domain);
    col->length = col->width * (co ? m->size : 1);
    col->output = finite_space(k, col->length);
    if (co)
        col->next = finite_space(k, col->length);
    for (i = 0; i < col->length && e; ++i, e = e->next) {
        unsigned result = bounded(k, e->first.text, size);
        if (co) {
            unsigned next = bounded(k, e->second.text, m->size);
            if (result >= size || next >= m->size)
                fault(k, at, "FIELD_MAP", "answer or successor is out of range",
                      "use the result alphabet and monoid carrier");
            col->next[i] = next;
        } else if (result >= size) {
            fault(k, at, "FIELD_MAP", "image outside the carrier",
                  "use an element of this monoid");
        }
        col->output[i] = result;
    }
    if (i != col->length || e) {
        if (co)
            fault(k, at, "FIELD_MAP", "invalid observation table",
                  "give one answer and successor per state and argument");
        fault(k, at, "FIELD_MAP", "wrong number of images",
              "give one image for each argument");
    }
    return col;
}

/* Start at the unit. Each reached element goes on the queue once.
   Appending a generator suffices by associativity. */
static unsigned reachable(Kernel *k, Schema *p)
{
    unsigned char seen[STATES] = {0}, queue[STATES];
    unsigned input, n = 1;
    Monoid *m = p->monoid;
    seen[m->unit] = 1;
    queue[0] = m->unit;
    for (input = 0; input < n; ++input) {
        Column *f;
        for (f = p->fields; f; f = f->rest) {
            unsigned i;
            spend(k);
            for (i = 0; i < f->width; ++i) {
                unsigned x = multiply_rank(k, m, queue[input], f->output[i]);
                if (!seen[x]) {
                    seen[x] = 1;
                    queue[n++] = x;
                }
            }
        }
    }
    /* Expose only reachable images to a containing signature. Use
       carrier order, independent of the order of the generators. */
    if (n <= ALPHABET_BOUND) {
        unsigned i, rank = 0;
        p->labels = finite_space(k, n);
        for (i = 0; i < m->size; ++i) {
            spend(k);
            if (seen[i])
                p->labels[rank++] = i;
        }
    }
    return n;
}

/* The old classes stand for all suffixes of length at most d - 1.
   Check every possible first observation, including each argument. */
static int agrees(Kernel *k, Column *f, unsigned x, unsigned y,
                  const unsigned char *old)
{
    for (; f; f = f->rest) {
        unsigned i;
        spend(k);
        for (i = 0; i < f->width; ++i) {
            unsigned a = x * f->width + i;
            unsigned b = y * f->width + i;
            spend(k);
            if (f->output[a] != f->output[b] || old[f->next[a]] != old[f->next[b]])
                return 0;
        }
    }
    return 1;
}

static unsigned partition(Kernel *k, Schema *p)
{
    unsigned char old[STATES] = {0};
    unsigned n = p->monoid->size;
    unsigned depth, count = 1;
    unsigned char *rep = finite_space(k, n);
    p->representative = rep;
    for (depth = 0; depth < p->monoid->depth; ++depth) {
        unsigned i, j;
        count = 0;
        for (i = 0; i < n; ++i) {
            spend(k);
            for (j = 0; j < i; ++j) {
                spend(k);
                if (rep[j] == j && old[j] == old[i] &&
                    agrees(k, p->fields, i, j, old))
                    break;
            }
            rep[i] = j;
            count += i == j;
        }
        if (!memcmp(old, rep, n))
            break;
        memcpy(old, rep, n);
    }
    if (count <= ALPHABET_BOUND) {
        unsigned i, rank = 0;
        p->labels = finite_space(k, count);
        for (i = 0; i < n; ++i) {
            spend(k);
            if (rep[i] == i)
                p->labels[rank++] = i;
        }
    }
    return count;
}

static Schema *signature(Kernel *k, Scope *s, Term *t)
{
    Field *f;
    Shape shape = t->as.quotient.kind == CELL ? CELLS : COCELLS;
    Schema *p = make_schema(k, shape, NULL, NULL, 0);
    Column **next = &p->fields;
    unsigned n = 0;
    for (f = t->as.quotient.fields; f; f = f->next) {
        spend(k);
        if (++n > FIELD_BOUND)
            fault(k, t->at, "FIELD_LIMIT", "signature exceeds 16 fields",
                  "split the signature");
        if (!f->mapped)
            fault(k, f->name.at, "FIELD_MAP", "missing field table",
                  "give gen for a cell or see for a cocell");
    }
    p->monoid = concrete_monoid(k, s, t->as.quotient.monoid);
    if (!p->monoid->size)
        fault(k, t->as.quotient.monoid->at, "MONOID_TABLE",
              "explicit fields need a numbered monoid",
              "use a finite table or its twist");
    for (f = t->as.quotient.fields; f; f = f->next) {
        if (find_field(k, p->fields, f->name.text))
            fault(k, f->name.at, "FIELD_DUPLICATE", "duplicate field",
                  "use each field name once");
        *next = read_field(k, s, p, f);
        next = &(*next)->rest;
    }
    n = shape == CELLS ? reachable(k, p) : partition(k, p);
    p->count = natural(k, n);
    return p;
}

static Code *column_code(Kernel *k, Column *col)
{
    Value *v = literal(k, L_COLUMN);
    v->literal->column = col;
    return constant(k, v);
}

static void no_behaviour(Kernel *k, Position at)
{
    fault(k, at, "COCELL_EXPECT", "expected a behaviour",
          "use a checked cocell quotient");
}

static Judgement observe(Kernel *k, Scope *s, Term *t)
{
    Judgement source = infer(k, s, t->as.operation.target);
    Schema *p = schema_of(source.type);
    TableEntry *e = t->as.operation.entries;
    Code *state = source.code;
    unsigned depth = 0;
    if (!p || p->shape != COCELLS)
        no_behaviour(k, t->at);
    for (; e; e = e->next) {
        Column *col;
        Code *arg;
        spend(k);
        if (++depth > p->monoid->depth)
            break;
        col = find_field(k, p->fields, e->first.text);
        if (!col)
            fault(k, e->first.at, "OBS_FIELD", "unknown observation",
                  "use a field of this cocell signature");
        arg = check(k, s, e->arg, quotient(k, col->domain));
        state = operation(k, e->next ? F_NEXT : F_ANSWER, column_code(k, col),
                          state, arg);
        if (!e->next)
            return (Judgement){state, quotient(k, col->range)};
    }
    fault(k, t->at, "OBS_LIMIT", "observation length is out of range",
          "give at least one step and stay within the monoid depth");
    return (Judgement){0};
}

Judgement table_term(Kernel *k, Scope *s, Term *t)
{
    Schema *p;
    Value *sort;
    if (t->form == MONOID_TERM)
        return read_monoid(k, t);
    if (t->form == OBSERVE_TERM)
        return observe(k, s, t);
    sort = node_value(k, F_PRESENTATION, NULL, NULL, NULL);
    if (!t->as.quotient.kind) {
        Code *param = check(k, s, t->as.quotient.monoid, sort);
        return (Judgement){operation(k, F_QUOT, param, NULL, NULL),
                           universe_value(k, 0)};
    }
    p = signature(k, s, t);
    if (t->form == PRESENT_TERM)
        return known(k, presentation(k, p), sort);
    return as_type(k, p);
}

static Code *fold_code(Kernel *k, Code *h)
{
    return operation(k, F_FOLD, h, NULL, NULL);
}

Code *cell_append(Kernel *k, Schema *p, Code *left, Code *right)
{
    Code *image = product_code(k, p->monoid, fold_code(k, left), fold_code(k, right));
    return operation(k, F_WRAP, image, NULL, NULL);
}

Judgement cell_push(Kernel *k, Schema *p, Scope *s, Term *t, Judgement h)
{
    Token field = t->as.operation.name;
    Column *col = find_field(k, p->fields, field.text);
    Code *arg, *image;
    if (!col)
        fault(k, field.at, "CELL_FIELD", "unknown cell",
              "use a field of this cell signature");
    arg = check(k, s, t->as.operation.arg, quotient(k, col->domain));
    image = operation(k, F_IMAGE, column_code(k, col), arg, NULL);
    image = product_code(k, p->monoid, fold_code(k, h.code), image);
    return (Judgement){operation(k, F_WRAP, image, NULL, NULL), h.type};
}

Judgement table_call(Kernel *k, Builtin fn, Call *call)
{
    Scope *s = call->scope;
    if (fn == B_FOLD) {
        Judgement j = infer(k, s, call->x);
        Schema *p = schema_of(j.type);
        if (!p || p->shape == COCELLS)
            fault(k, call->at, "CELL_EXPECT", "expected a cell history",
                  "use a checked cell quotient");
        if (p->shape == CELLS)
            return (Judgement){fold_code(k, j.code), quotient(k, carrier(k, p->monoid))};
        if (p->shape == RULES || p->shape == TRACES)
            return j;
        return (Judgement){operation(k, F_SOME, j.code, NULL, NULL),
                           quotient(k, make_schema(k, OPTIONAL, p, NULL, 0))};
    }
    if (fn == B_UNFOLD) {
        Schema *p = alphabet(k, s, call->x);
        Code *state, *desc;
        if (p->shape != COCELLS)
            no_behaviour(k, call->at);
        state = check(k, s, call->y, quotient(k, carrier(k, p->monoid)));
        desc = constant(k, presentation(k, p));
        return (Judgement){operation(k, F_STATE, desc, state, NULL), quotient(k, p)};
    }
    return context_call(k, fn, call);
}

Value *table_reduce(Kernel *k, Operation op, Value *a, Value *b, Value *c)
{
    Column *col;
    int index;
    if (op == F_TIMES)
        return multiply(k, a, b, c);
    if (op == F_FOLD)
        return is_op(a, F_WRAP) ? a->a : NULL;
    if (op == F_WRAP)
        return is_op(a, F_FOLD) ? a->a : NULL;
    if (op == F_STATE) {
        Schema *p = a->literal->schema;
        if (named(p->count->digits, "1"))
            return number_value(k, 0);
        index = rank_value(k, carrier(k, p->monoid), b);
        if (index >= 0 && (unsigned)index < p->monoid->size)
            return number_value(k, p->representative[index]);
        return NULL;
    }
    col = a->literal->column;
    if (op == F_IMAGE) {
        index = rank_value(k, col->domain, b);
        if (index < 0 && col->width) {
            unsigned i;
            for (i = 1; i < col->width; ++i) {
                spend(k);
                if (col->output[i] != col->output[0])
                    return NULL;
            }
            index = 0;
        }
        if (index >= 0 && (unsigned)index < col->width)
            return unrank(k, col->range, col->output[index]);
    } else if (col->width) {
        unsigned start = 0, end = col->length, stride = 1;
        unsigned char *answers = op == F_NEXT ? col->next : col->output;
        unsigned i, answer;
        if (is_literal(b, L_NUMBER)) {
            unsigned state = bounded(k, b->literal->number->digits, STATES - 1);
            start = state * col->width;
            end = start + col->width;
        }
        index = rank_value(k, col->domain, c);
        if (index >= 0) {
            if ((unsigned)index >= col->width)
                return NULL;
            start += (unsigned)index;
            stride = col->width;
        }
        if (start >= end || end > col->length)
            return NULL;
        /* If the state or argument is neutral, require the same answer
           on the entire remaining rectangle of table entries. */
        answer = answers[start];
        for (i = start + stride; i < end; i += stride) {
            spend(k);
            if (answer != answers[i])
                return NULL;
        }
        return op == F_NEXT ? number_value(k, answer) : unrank(k, col->range, answer);
    }
    return NULL;
}
