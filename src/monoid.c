#include "finite.h"

#include <string.h>

Value *monoid_value(Kernel *k, Monoid *m)
{
    Value *v = literal(k, L_MONOID);
    v->literal->monoid = m;
    return v;
}

static Judgement checked_monoid(Kernel *k, Monoid *m)
{
    return known(k, monoid_value(k, m), node_value(k, F_MONOID, NULL, NULL, NULL));
}

Monoid *image_monoid(Kernel *k, Schema *schema)
{
    Monoid *m;
    if (schema->shape == CELLS || schema->shape == COCELLS)
        return schema->monoid;
    m = finite_space(k, sizeof(Monoid));
    m->compact = schema;
    m->depth = 1;
    return m;
}

Monoid *concrete_monoid(Kernel *k, Scope *s, Term *t)
{
    Value *type = node_value(k, F_MONOID, NULL, NULL, NULL);
    Code *e = check(k, s, t, type);
    Value *v = eval(k, e, environment(s));
    if (!is_literal(v, L_MONOID))
        fault(k, t->at, "MONOID_EXPECT", "expected a concrete monoid",
              "use a checked table or twist");
    return v->literal->monoid;
}

int same_monoid(Kernel *k, Monoid *m, Monoid *n)
{
    while (m != n) {
        spend(k);
        if (!m || !n || m->size != n->size || m->unit != n->unit ||
            m->depth != n->depth)
            return 0;
        if (m->compact || n->compact)
            return same_schema(k, m->compact, n->compact);
        if (!m->base && !n->base)
            return !memcmp(m->table, n->table, m->size * m->size);
        m = m->base;
        n = n->base;
    }
    return 1;
}

static void wrong_unit(Kernel *k, Position at)
{
    fault(k, at, "MONOID_UNIT", "invalid two-sided identity",
          "check both the row and the column of the unit");
}

static unsigned product(Monoid *m, unsigned x, unsigned y)
{
    return m->table[x * m->size + y];
}

Judgement read_monoid(Kernel *k, Term *t)
{
    Monoid *m = finite_space(k, sizeof(Monoid));
    TableEntry *e = t->as.table.rows;
    unsigned n = bounded(k, t->as.table.size.text, TABLE_BOUND);
    unsigned x, y, z;
    if (!n || n > TABLE_BOUND)
        fault(k, t->as.table.size.at, "MONOID_SIZE", "monoid size is outside 1 to 16",
              "use a table with 1 to 16 elements");
    m->size = n;
    m->unit = bounded(k, t->as.table.identity.text, n - 1);
    if (m->unit >= n)
        wrong_unit(k, t->as.table.identity.at);
    m->depth = bounded(k, t->as.table.depth.text, QUERY_BOUND);
    if (!m->depth || m->depth > QUERY_BOUND)
        fault(k, t->as.table.depth.at, "OBS_DEPTH", "depth is outside 1 to 16",
              "give a finite positive depth up to 16");
    m->table = finite_space(k, n * n);
    for (x = 0; x < n * n && e; ++x, e = e->next) {
        unsigned result = bounded(k, e->first.text, n - 1);
        if (result >= n)
            fault(k, e->first.at, "MONOID_CLOSED", "product outside the carrier",
                  "use an element of this monoid");
        m->table[x] = result;
    }
    if (e || x != n * n)
        fault(k, t->at, "MONOID_TOTAL", "incomplete or excess product table",
              "give exactly one entry per ordered pair");
    for (x = 0; x < n; ++x) {
        spend(k);
        if (product(m, m->unit, x) != x || product(m, x, m->unit) != x)
            wrong_unit(k, t->as.table.identity.at);
    }
    for (x = 0; x < n; ++x) {
        for (y = 0; y < n; ++y) {
            for (z = 0; z < n; ++z) {
                spend(k);
                if (product(m, product(m, x, y), z) != product(m, x, product(m, y, z)))
                    fault(k, t->at, "MONOID_ASSOC", "product is not associative",
                          "check both products of each triple");
            }
        }
    }
    return checked_monoid(k, m);
}

static Monoid *twist(Kernel *k, Position at, Monoid *m)
{
    Monoid *tw;
    if (m->size > TABLE_BOUND)
        fault(k, at, "TW_LIMIT", "twist exceeds the carrier limit",
              "use a base of at most 16 elements");
    tw = finite_space(k, sizeof(Monoid));
    tw->base = m;
    tw->size = m->size * m->size;
    tw->depth = m->depth;
    tw->unit = m->unit * m->size + m->unit;
    return tw;
}

Schema *carrier(Kernel *k, Monoid *m)
{
    Schema *p;
    enter(k);
    if (m->base) {
        Schema *a = carrier(k, m->base);
        p = make_schema(k, PRODUCT, a, a, 0);
    } else if (m->compact) {
        p = m->compact;
        if (p->shape != RULES && p->shape != TRACES)
            p = make_schema(k, OPTIONAL, p, NULL, 0);
    } else {
        p = make_schema(k, CARRIER, NULL, NULL, m->size);
        p->monoid = m;
    }
    leave(k);
    return p;
}

Value *monoid_unit(Kernel *k, Monoid *m)
{
    Value *v;
    enter(k);
    if (m->base) {
        Value *e = monoid_unit(k, m->base);
        v = node_value(k, F_PAIR, e, e, NULL);
    } else if (!m->compact) {
        v = number_value(k, m->unit);
    } else if (m->compact->shape == RULES || m->compact->shape == TRACES) {
        v = history_unit(k, m->compact);
    } else {
        v = node_value(k, F_NONE, NULL, NULL, NULL);
    }
    leave(k);
    return v;
}

/* The rank of (l,r) is l*n + r. Multiply the right coordinates in
   the opposite order. Use the same action for generated histories. */
unsigned multiply_rank(Kernel *k, Monoid *m, unsigned x, unsigned y)
{
    unsigned result;
    enter(k);
    if (m->base) {
        unsigned n = m->base->size;
        unsigned l = multiply_rank(k, m->base, x / n, y / n);
        unsigned r = multiply_rank(k, m->base, y % n, x % n);
        result = l * n + r;
    } else {
        result = product(m, x, y);
    }
    leave(k);
    return result;
}

Code *product_code(Kernel *k, Monoid *m, Code *x, Code *y)
{
    return operation(k, F_TIMES, constant(k, monoid_value(k, m)), x, y);
}

Judgement context_call(Kernel *k, Builtin fn, Call *call)
{
    Scope *s = call->scope;
    Monoid *m = concrete_monoid(k, s, call->x);
    Schema *p;
    Value *type;
    Code *x, *y;
    if (fn == B_TW)
        return checked_monoid(k, twist(k, call->at, m));
    p = carrier(k, m);
    type = quotient(k, p);
    if (fn == B_CARRIER)
        return as_type(k, p);
    if (fn == B_ONE)
        return known(k, monoid_unit(k, m), type);
    if (fn == B_ACT) {
        Schema *pair = make_schema(k, PRODUCT, p, p, 0);
        Code *context = check(k, s, call->y, quotient(k, pair));
        Code *arg = check(k, s, call->z, type);
        Code *left = operation(k, F_FIRST, context, NULL, NULL);
        x = product_code(k, m, left, arg);
        y = operation(k, F_SECOND, context, NULL, NULL);
    } else {
        x = check(k, s, call->y, type);
        y = check(k, s, call->z, type);
    }
    return (Judgement){product_code(k, m, x, y), type};
}

static Value *coordinate(Kernel *k, Operation op, Value *v)
{
    return reduce_finite(k, op, v, NULL, NULL);
}

/* Open monoid terms use a word with adjacent constants contracted.
   Association and the unit are valid under every substitution. */
Value *multiply(Kernel *k, Value *code, Value *x, Value *y)
{
    Monoid *m = code->literal->monoid;
    unsigned l, r;
    if (m->base) {
        Value *base = monoid_value(k, m->base);
        Value *a = coordinate(k, F_FIRST, x);
        Value *b = coordinate(k, F_FIRST, y);
        Value *left = reduce_finite(k, F_TIMES, base, a, b);
        Value *right;
        a = coordinate(k, F_SECOND, y);
        b = coordinate(k, F_SECOND, x);
        right = reduce_finite(k, F_TIMES, base, a, b);
        return reduce_finite(k, F_PAIR, left, right, NULL);
    }
    if (m->compact) {
        Schema *p = m->compact;
        if (p->shape == RULES)
            return reduce_finite(k, F_UNION, x, y, NULL);
        if (p->shape == TRACES)
            return reduce_finite(k, F_APPEND, presentation(k, p), x, y);
        /* A known write discards the whole prefix. In a normalized
           product it can also head a word with a neutral tail.
           Keep the tail since it can still replace this write. */
        if (is_op(x, F_NONE) || is_op(y, F_SOME) ||
            (is_op(y, F_TIMES) && is_op(y->b, F_SOME)))
            return y;
        if (is_op(y, F_NONE))
            return x;
        if (is_op(x, F_TIMES)) {
            Value *tail = reduce_finite(k, F_TIMES, code, x->c, y);
            return reduce_finite(k, F_TIMES, code, x->b, tail);
        }
        return NULL;
    }
    l = is_literal(x, L_NUMBER) ? bounded(k, x->literal->number->digits, m->size - 1)
                                 : m->size;
    r = is_literal(y, L_NUMBER) ? bounded(k, y->literal->number->digits, m->size - 1)
                                 : m->size;
    if (l == m->unit)
        return y;
    if (r == m->unit)
        return x;
    if (l < m->size && r < m->size)
        return number_value(k, product(m, l, r));
    if (is_op(x, F_TIMES)) {
        Value *tail = reduce_finite(k, F_TIMES, code, x->c, y);
        return reduce_finite(k, F_TIMES, code, x->b, tail);
    }
    if (l < m->size && is_op(y, F_TIMES) && is_literal(y->b, L_NUMBER)) {
        Value *head = reduce_finite(k, F_TIMES, code, x, y->b);
        return reduce_finite(k, F_TIMES, code, head, y->c);
    }
    return NULL;
}
