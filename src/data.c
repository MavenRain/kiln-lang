#include "finite.h"

#include <string.h>

/* A compact label family stands for its nullary cells and the monoid
   of writes. It carries every parameter of the family, even for zero
   labels. Only the expression for the number of labels is shared. */
Schema *index_schema(Kernel *k, Count *count)
{
    Schema *p = finite_space(k, sizeof(Schema));
    p->shape = INDEXED;
    p->count = count;
    return p;
}

Schema *make_schema(Kernel *k, Shape shape, Schema *a, Schema *b, unsigned n)
{
    Schema *p = finite_space(k, sizeof(Schema));
    p->shape = shape;
    p->a = a;
    p->b = b;
    p->bound = n;
    switch (shape) {
    case SINGLE:
        p->count = natural(k, 1);
        break;
    case LOGICAL:
        p->count = natural(k, 2);
        break;
    case INDEXED:
    case CARRIER:
        p->count = natural(k, n);
        break;
    case PRODUCT:
    case TAGGED:
        p->count = formula(k, shape == PRODUCT ? TIMES : PLUS, a->count, b->count);
        break;
    case OPTIONAL:
        p->count = formula(k, PLUS, natural(k, 1), a->count);
        break;
    case WORDS:
        p->count = formula(k, SERIES, a->count, natural(k, n));
        break;
    case MAPPING:
        p->count = formula(k, POWER, formula(k, PLUS, natural(k, 1), b->count),
                           a->count);
        break;
    case RULES:
        p->count = formula(k, POWER, natural(k, 2), natural(k, n));
        break;
    case TRACES:
        p->count = finite_space(k, sizeof(Count));
        p->count->form = TRACE_SIZE;
        p->count->trace = p;
        break;
    case CELLS:
    case COCELLS:
    case BUILDS:
        /* The count depends on reachability or observation classes. */
        break;
    }
    return p;
}

/* Tables need a small, explicit ranking. The left coordinate changes
   slowly in a product. Sum ranks start with the left injection. */
unsigned width(Kernel *k, Schema *p)
{
    unsigned w = ALPHABET_BOUND + 1;
    enter(k);
    switch (p->shape) {
    case SINGLE:
    case LOGICAL:
    case INDEXED:
    case CARRIER:
    case CELLS:
    case COCELLS:
        if (p->count->form == DECIMAL)
            w = bounded(k, p->count->digits, ALPHABET_BOUND);
        break;
    case PRODUCT:
    case TAGGED: {
        unsigned x = width(k, p->a);
        unsigned y = width(k, p->b);
        if (x <= ALPHABET_BOUND && y <= ALPHABET_BOUND)
            w = p->shape == PRODUCT ? x * y : x + y;
        break;
    }
    case OPTIONAL:
        w = 1 + width(k, p->a);
        break;
    case WORDS: {
        unsigned i, x = width(k, p->a);
        w = 1;
        if (x)
            for (i = 0; i < p->bound && w <= ALPHABET_BOUND; ++i) {
                spend(k);
                w = 1 + x * w;
            }
        break;
    }
    case MAPPING: {
        unsigned i, keys = width(k, p->a);
        unsigned values = width(k, p->b);
        w = 1;
        if (values)
            for (i = 0; i < keys && w <= ALPHABET_BOUND; ++i) {
                spend(k);
                w *= 1 + values;
            }
        break;
    }
    case RULES:
    case TRACES:
        w = history_width(k, p);
        break;
    case BUILDS:
        w = build_width(p);
        break;
    }
    leave(k);
    return w > ALPHABET_BOUND ? ALPHABET_BOUND + 1 : w;
}

static int table_rank(Kernel *k, Schema *p, Value *v)
{
    unsigned i, n = width(k, p);
    int image = -1;
    if (!p->labels || n > ALPHABET_BOUND)
        return -1;
    if (p->shape == CELLS && is_op(v, F_WRAP))
        image = rank_value(k, carrier(k, p->monoid), v->a);
    if (p->shape == COCELLS && is_literal(v, L_NUMBER))
        image = (int)bounded(k, v->literal->number->digits, p->monoid->size - 1);
    for (i = 0; i < n; ++i) {
        spend(k);
        if (image == p->labels[i])
            return (int)i;
    }
    return -1;
}

static int map_rank(Kernel *k, Schema *p, Value *map)
{
    unsigned keys = width(k, p->a);
    unsigned radix = 1 + width(k, p->b);
    unsigned result = 0, i;
    if (!keys || radix == 1)
        return 0;
    for (i = keys; i; --i) {
        Value *key = unrank(k, p->a, i - 1);
        Value *item = reduce_finite(k, F_GET, key, map, NULL);
        result *= radix;
        if (is_op(item, F_SOME)) {
            int value = rank_value(k, p->b, item->a);
            if (value < 0)
                return -1;
            result += 1 + value;
        } else if (!is_op(item, F_NONE)) {
            return -1;
        }
    }
    return (int)result;
}

int rank_value(Kernel *k, Schema *p, Value *v)
{
    int rank = -1;
    enter(k);
    if (p->shape == CELLS || p->shape == COCELLS) {
        rank = table_rank(k, p, v);
    } else if (p->shape == RULES || p->shape == TRACES) {
        rank = history_rank(k, p, v);
    } else if (p->shape == WORDS && is_op(v, F_NIL)) {
        rank = 0;
    } else if (p->shape == WORDS && is_op(v, F_CONS)) {
        int x = rank_value(k, p->a, v->a);
        int rest = rank_value(k, p, v->b);
        if (x >= 0 && rest >= 0)
            rank = 1 + x + (int)width(k, p->a) * rest;
    } else if (p->shape == MAPPING) {
        rank = map_rank(k, p, v);
    } else if (is_literal(v, L_NUMBER)) {
        rank = (int)bounded(k, v->literal->number->digits, ALPHABET_BOUND);
    } else if (p->shape == PRODUCT && is_op(v, F_PAIR)) {
        int x = rank_value(k, p->a, v->a);
        int y = rank_value(k, p->b, v->b);
        if (x >= 0 && y >= 0)
            rank = x * (int)width(k, p->b) + y;
    } else if (p->shape == TAGGED && is_op(v, F_LEFT)) {
        rank = rank_value(k, p->a, v->a);
    } else if (p->shape == TAGGED && is_op(v, F_RIGHT)) {
        int y = rank_value(k, p->b, v->a);
        if (y >= 0)
            rank = (int)width(k, p->a) + y;
    } else if (p->shape == OPTIONAL && is_op(v, F_NONE)) {
        rank = 0;
    } else if (p->shape == OPTIONAL && is_op(v, F_SOME)) {
        int x = rank_value(k, p->a, v->a);
        if (x >= 0)
            rank = 1 + x;
    }
    if (rank < 0 && width(k, p) == 1)
        rank = 0;
    leave(k);
    return rank;
}

Value *unrank(Kernel *k, Schema *p, unsigned index)
{
    Value *v;
    enter(k);
    if (p->shape == PRODUCT) {
        unsigned w = width(k, p->b);
        if (!w)
            exhausted(k);
        Value *x = unrank(k, p->a, index / w);
        Value *y = unrank(k, p->b, index % w);
        v = node_value(k, F_PAIR, x, y, NULL);
    } else if (p->shape == TAGGED) {
        unsigned w = width(k, p->a);
        if (index < w)
            v = node_value(k, F_LEFT, unrank(k, p->a, index), NULL, NULL);
        else
            v = node_value(k, F_RIGHT, unrank(k, p->b, index - w), NULL, NULL);
    } else if (p->shape == OPTIONAL) {
        v = index ? node_value(k, F_SOME, unrank(k, p->a, index - 1), NULL, NULL)
                  : node_value(k, F_NONE, NULL, NULL, NULL);
    } else if (p->shape == CELLS || p->shape == COCELLS) {
        if (!p->labels || index >= width(k, p))
            exhausted(k);
        if (p->shape == CELLS) {
            Value *image = unrank(k, carrier(k, p->monoid), p->labels[index]);
            v = node_value(k, F_WRAP, image, NULL, NULL);
        } else {
            v = number_value(k, p->labels[index]);
        }
    } else if (p->shape == RULES || p->shape == TRACES) {
        v = history_unrank(k, p, index);
    } else if (p->shape == WORDS) {
        if (!index) {
            v = node_value(k, F_NIL, NULL, NULL, NULL);
        } else {
            unsigned radix = width(k, p->a);
            Value *x, *tail;
            if (!radix)
                exhausted(k);
            x = unrank(k, p->a, (index - 1) % radix);
            tail = unrank(k, p, (index - 1) / radix);
            v = node_value(k, F_CONS, x, tail, NULL);
        }
    } else if (p->shape == MAPPING) {
        unsigned radix = 1 + width(k, p->b);
        unsigned i;
        v = node_value(k, F_BLANK, NULL, NULL, NULL);
        if (index && radix == 1)
            exhausted(k);
        for (i = 0; index; ++i, index /= radix) {
            unsigned digit = index % radix;
            spend(k);
            if (digit) {
                Value *key = unrank(k, p->a, i);
                Value *item = unrank(k, p->b, digit - 1);
                v = node_value(k, F_PUT, key, item, v);
            }
        }
    } else {
        v = number_value(k, index);
    }
    leave(k);
    return v;
}

static Schema *description(Kernel *k, Builtin fn, Call *call)
{
    Scope *s = call->scope;
    Schema *a, *b;
    unsigned n;
    switch (fn) {
    case B_UNIT_TYPE: return make_schema(k, SINGLE, NULL, NULL, 0);
    case B_BOOL: return make_schema(k, LOGICAL, NULL, NULL, 0);
    case B_OPTION:
        return make_schema(k, OPTIONAL, alphabet(k, s, call->x), NULL, 0);
    case B_LIST:
    case B_BYTES:
        n = capacity(k, call->x);
        a = fn == B_LIST ? alphabet(k, s, call->y) :
                           index_schema(k, natural(k, 256));
        return make_schema(k, WORDS, a, NULL, n);
    case B_WORD:
        a = index_schema(k, natural(k, 256));
        b = a;
        for (n = 1; n < 32; ++n)
            b = make_schema(k, PRODUCT, a, b, 0);
        return b;
    default:
        a = alphabet(k, s, call->x);
        b = alphabet(k, s, call->y);
        return make_schema(k, fn == B_MAP ? MAPPING : fn == B_SUM ? TAGGED : PRODUCT,
                           a, b, 0);
    }
}

static Judgement pair_term(Kernel *k, Call *call)
{
    Code *x, *y;
    Value *type = call->expected;
    Scope *s = call->scope;
    if (type) {
        Schema *p = expect_shape(k, call, PRODUCT);
        x = check(k, s, call->x, quotient(k, p->a));
        y = check(k, s, call->y, quotient(k, p->b));
    } else {
        Judgement l = infer(k, s, call->x);
        Judgement r = infer(k, s, call->y);
        Schema *a = need_schema(k, call->x->at, l.type);
        Schema *b = need_schema(k, call->y->at, r.type);
        type = quotient(k, make_schema(k, PRODUCT, a, b, 0));
        x = l.code;
        y = r.code;
    }
    return (Judgement){operation(k, F_PAIR, x, y, NULL), type};
}

static Judgement map_term(Kernel *k, Builtin fn, Call *call)
{
    Scope *s = call->scope;
    Value *type = call->expected;
    Schema *p;
    Code *map, *key, *item;
    if (fn == B_BLANK) {
        expect_shape(k, call, MAPPING);
        return (Judgement){operation(k, F_BLANK, NULL, NULL, NULL), type};
    }
    if (fn == B_PUT && !type && call->z->form == ATOM &&
        call->z->as.atom.kind == NAME && named(call->z->as.atom.text, "blank")) {
        Judgement key_term = infer(k, s, call->x);
        Judgement item_term = infer(k, s, call->y);
        Schema *domain = need_schema(k, call->x->at, key_term.type);
        Schema *range = need_schema(k, call->y->at, item_term.type);
        type = quotient(k, make_schema(k, MAPPING, domain, range, 0));
        map = check(k, s, call->z, type);
        return (Judgement){operation(k, F_PUT, key_term.code, item_term.code, map), type};
    }
    if (fn == B_GET || !type) {
        Judgement j = infer(k, s, fn == B_GET ? call->y : call->z);
        map = j.code;
        type = j.type;
        p = schema_of(type);
        if (!p || p->shape != MAPPING)
            mismatch(k, call->at);
    } else {
        p = expect_shape(k, call, MAPPING);
        map = NULL;
    }
    key = check(k, s, call->x, quotient(k, p->a));
    if (fn == B_GET) {
        Schema *result = make_schema(k, OPTIONAL, p->b, NULL, 0);
        return (Judgement){operation(k, F_GET, key, map, NULL), quotient(k, result)};
    }
    item = check(k, s, call->y, quotient(k, p->b));
    if (!map)
        map = check(k, s, call->z, type);
    return (Judgement){operation(k, F_PUT, key, item, map), type};
}

Judgement data_call(Kernel *k, Builtin fn, Call *call)
{
    Scope *s = call->scope;
    Operation op;
    Schema *p;
    Code *x = NULL, *y = NULL;
    switch (fn) {
    case B_UNIT:
    case B_FALSE:
    case B_TRUE:
        p = make_schema(k, fn == B_UNIT ? SINGLE : LOGICAL, NULL, NULL, 0);
        return known(k, number_value(k, fn == B_TRUE), quotient(k, p));
    case B_PAIR:
        return pair_term(k, call);
    case B_FIRST:
    case B_SECOND: {
        Judgement j = infer(k, s, call->x);
        p = schema_of(j.type);
        if (!p || p->shape != PRODUCT)
            mismatch(k, call->at);
        op = fn == B_FIRST ? F_FIRST : F_SECOND;
        return (Judgement){operation(k, op, j.code, NULL, NULL),
                           quotient(k, fn == B_FIRST ? p->a : p->b)};
    }
    case B_INL:
    case B_INR:
        p = expect_shape(k, call, TAGGED);
        op = fn == B_INL ? F_LEFT : F_RIGHT;
        x = check(k, s, call->x, quotient(k, fn == B_INL ? p->a : p->b));
        break;
    case B_NONE:
    case B_SOME:
        p = expect_shape(k, call, OPTIONAL);
        op = fn == B_SOME ? F_SOME : F_NONE;
        if (fn == B_SOME)
            x = check(k, s, call->x, quotient(k, p->a));
        break;
    case B_NIL:
    case B_CONS:
        p = expect_shape(k, call, WORDS);
        op = fn == B_NIL ? F_NIL : F_CONS;
        if (fn == B_CONS) {
            Schema *tail;
            if (!p->bound)
                fault(k, call->at, "LIST_FULL", "list capacity exhausted",
                      "increase the capacity or use nil");
            x = check(k, s, call->x, quotient(k, p->a));
            tail = make_schema(k, WORDS, p->a, NULL, p->bound - 1);
            y = check(k, s, call->y, quotient(k, tail));
        }
        break;
    case B_BLANK:
    case B_PUT:
    case B_GET:
        return map_term(k, fn, call);
    default:
        return as_type(k, description(k, fn, call));
    }
    return (Judgement){operation(k, op, x, y, NULL), call->expected};
}

Judgement selection(Kernel *k, Scope *s, Term *t, Value *expected)
{
    Term *target = t->as.operation.target;
    Judgement index = infer(k, s, target);
    Schema *p = schema_of(index.type);
    unsigned n = p ? width(k, p) : 0;
    TableEntry *entry = t->as.operation.entries;
    Code *branches = NULL, **tail = &branches;
    Code *schema;
    if (!n || n > ALPHABET_BOUND)
        fault(k, target->at, "SELECT_INDEX", "invalid finite index type",
              "use a nonempty table alphabet");
    for (; entry && n; entry = entry->next, --n) {
        Code *x;
        spend(k);
        if (!expected) {
            Judgement j = infer(k, s, entry->arg);
            expected = j.type;
            x = j.code;
        } else {
            x = check(k, s, entry->arg, expected);
        }
        if (expected->op != K_I && !is_op(expected, F_QUOT))
            mismatch(k, entry->arg->at);
        *tail = operation(k, F_BRANCH, x, NULL, NULL);
        tail = &(*tail)->b;
    }
    if (entry || n)
        fault(k, t->at, "SELECT_SIZE", "invalid branch count",
              "give one branch per finite index");
    schema = constant(k, presentation(k, p));
    return (Judgement){operation(k, F_CHOICE, schema, index.code, branches), expected};
}

/* Never infer distinctness from a failed conversion of open terms. */
static int closed_label(Kernel *k, Value *x)
{
    int closed;
    if (!x)
        return 1;
    if (x->op == K_LITERAL)
        return 1;
    if (x->op != K_FINITE)
        return 0;
    enter(k);
    switch (x->key) {
    case F_PAIR: case F_LEFT: case F_RIGHT: case F_NONE: case F_SOME:
    case F_NIL: case F_CONS: case F_BLANK: case F_PUT: case F_WRAP:
    case F_EMPTY: case F_SINGLETON: case F_UNION:
        closed = closed_label(k, x->a) && closed_label(k, x->b) &&
                 closed_label(k, x->c);
        break;
    default:
        closed = 0;
    }
    leave(k);
    return closed;
}

/* Pull a binding through other bindings only when the keys are
   different under every substitution. */
static Value *extract(Kernel *k, Value *key, Value *map, Value **item)
{
    Value *rest = map;
    if (!is_op(map, F_PUT))
        return map;
    enter(k);
    if (equal(k, key, map->a)) {
        *item = map->b;
        rest = map->c;
    } else if (closed_label(k, key) && closed_label(k, map->a)) {
        Value *tail = extract(k, key, map->c, item);
        if (*item)
            rest = node_value(k, F_PUT, map->a, map->b, tail);
    }
    leave(k);
    return rest;
}

int map_equal(Kernel *k, Value *a, Value *b)
{
    Value *item = NULL;
    Value *rest = extract(k, a->a, b, &item);
    return item && equal(k, a->b, item) && equal(k, a->c, rest);
}

Value *data_reduce(Kernel *k, Operation op, Value *a, Value *b, Value *c)
{
    if (op == F_PAIR && is_op(a, F_FIRST) && is_op(b, F_SECOND) &&
        equal(k, a->a, b->a))
        return a->a;
    if ((op == F_FIRST || op == F_SECOND) && is_op(a, F_PAIR))
        return op == F_FIRST ? a->a : a->b;
    if (op == F_CHOICE) {
        int i = rank_value(k, a->literal->schema, b);
        if (i < 0) {
            Value *branch;
            /* A finite choice of present values is present even at
               a neutral index. Keep that index on the payload. */
            if (is_op(c->a, F_SOME)) {
                Value *payloads = NULL, **tail = &payloads;
                for (branch = c; branch; branch = branch->b) {
                    spend(k);
                    if (!is_op(branch->a, F_SOME))
                        return NULL;
                    *tail = node_value(k, F_BRANCH, branch->a->a, NULL, NULL);
                    tail = &(*tail)->b;
                }
                return node_value(k, F_SOME,
                                  reduce_finite(k, F_CHOICE, a, b, payloads), NULL, NULL);
            }
            for (branch = c->b; branch; branch = branch->b)
                if (!equal(k, branch->a, c->a))
                    return NULL;
            return c->a;
        }
        while (i-- && c) {
            spend(k);
            c = c->b;
        }
        return c ? c->a : NULL;
    }
    if (op == F_PUT) {
        Value *old = NULL;
        Value *rest = extract(k, a, c, &old);
        if (old)
            return node_value(k, F_PUT, a, b, rest);
    }
    if (op == F_GET) {
        while (is_op(b, F_PUT)) {
            spend(k);
            if (equal(k, a, b->a))
                return node_value(k, F_SOME, b->b, NULL, NULL);
            if (!closed_label(k, a) || !closed_label(k, b->a))
                return NULL;
            b = b->c;
        }
        if (is_op(b, F_BLANK))
            return node_value(k, F_NONE, NULL, NULL, NULL);
        return node_value(k, F_GET, a, b, NULL);
    }
    return NULL;
}
