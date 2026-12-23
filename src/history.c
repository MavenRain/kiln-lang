#include "finite.h"

#include <string.h>

/* RuleSet is the free finite join semilattice on action keys. Keep
   variables as summands. Set inclusion compares all the summands, so
   the laws also hold before a caller supplies any concrete key. */
static int included(Kernel *k, Value *x, Value *y)
{
    int ok;
    enter(k);
    if (x == y || is_op(x, F_EMPTY))
        ok = 1;
    else if (is_op(x, F_UNION))
        ok = included(k, x->a, y) && included(k, x->b, y);
    else if (is_op(y, F_UNION))
        ok = included(k, x, y->a) || included(k, x, y->b);
    else
        ok = equal(k, x, y);
    leave(k);
    return ok;
}

int set_equal(Kernel *k, Value *a, Value *b)
{
    return included(k, a, b) && included(k, b, a);
}

/* A negative result means that this computation needs a key or set
   supplied by a binder. A comparison failure is not a proof of absence. */
static int member(Kernel *k, Value *set, Value *key)
{
    int result = -1;
    enter(k);
    if (is_op(set, F_EMPTY)) {
        result = 0;
    } else if (is_op(set, F_SINGLETON)) {
        if (equal(k, set->a, key))
            result = 1;
        else if (is_literal(set->a, L_NUMBER) && is_literal(key, L_NUMBER))
            result = 0;
    } else if (is_op(set, F_UNION)) {
        int x = member(k, set->a, key);
        int y = member(k, set->b, key);
        if (x == 1 || y == 1)
            result = 1;
        else if (!x && !y)
            result = 0;
    }
    leave(k);
    return result;
}

static Value *key_type(Kernel *k, unsigned n)
{
    return quotient(k, index_schema(k, natural(k, n)));
}

static Value *set_type(Kernel *k, unsigned n)
{
    return quotient(k, make_schema(k, RULES, NULL, NULL, n));
}

static Judgement trace_type(Kernel *k, Call *call)
{
    Scope *s = call->scope;
    unsigned n = capacity(k, call->x);
    Schema *p;
    Code *domain, *range, *pi, *body;
    Value *type, *fn;
    unsigned i, j;
    if (n > TRACE_BOUND)
        fault(k, call->x->at, "TRACE_BOUND", "trace capacity exceeds 8",
              "use at most 8 action keys");
    p = make_schema(k, TRACES, NULL, NULL, n);
    domain = constant(k, key_type(k, n));
    range = constant(k, set_type(k, n));
    pi = binder_code(k, K_PI, ++k->fresh, domain, range);
    type = eval(k, pi, NULL);
    body = check(k, s, call->y, type);
    fn = eval(k, body, environment(s));
    for (i = 0; i < n; ++i) {
        Value *inputs = apply(k, fn, number_value(k, i));
        for (j = 0; j < n; ++j) {
            int present = member(k, inputs, number_value(k, j));
            if (present < 0)
                fault(k, call->y->at, "TRACE_INPUTS", "input set is not closed",
                      "give concrete declared inputs for each action");
            if (present)
                p->inputs[i] |= 1u << j;
        }
    }
    return as_type(k, p);
}

static Value *summary(Kernel *k, Summary state)
{
    Value *v = literal(k, L_SUMMARY);
    v->literal->summary = finite_space(k, sizeof(Summary));
    *v->literal->summary = state;
    return v;
}

static Value *empty(Kernel *k)
{
    return node_value(k, F_EMPTY, NULL, NULL, NULL);
}

static void not_history(Kernel *k, Position at)
{
    fault(k, at, "CELL_EXPECT", "expected a cell history",
          "use a checked cell quotient");
}

Value *history_unit(Kernel *k, Schema *p)
{
    if (p->shape == CELLS) {
        Value *e = monoid_unit(k, p->monoid);
        return node_value(k, F_WRAP, e, NULL, NULL);
    }
    if (p->shape == RULES)
        return empty(k);
    return summary(k, (Summary){0});
}

static Judgement nil_cell(Kernel *k, Call *call)
{
    Schema *p = alphabet(k, call->scope, call->x);
    if (p->shape != CELLS && p->shape != RULES && p->shape != TRACES)
        not_history(k, call->at);
    return known(k, history_unit(k, p), quotient(k, p));
}

Judgement history_push(Kernel *k, Scope *s, Term *t)
{
    Judgement h = infer(k, s, t->as.operation.target);
    Schema *p = schema_of(h.type);
    Token name = t->as.operation.name;
    Code *arg, *result;
    Operation op = F_SINGLETON;
    if (!p || (p->shape != CELLS && p->shape != RULES && p->shape != TRACES))
        not_history(k, t->at);
    if (p->shape == CELLS)
        return cell_push(k, p, s, t, h);
    if (p->shape == TRACES && named(name.text, "start"))
        op = F_START;
    else if (p->shape == TRACES && named(name.text, "finish"))
        op = F_FINISH;
    else if (p->shape != RULES || !named(name.text, "add"))
        fault(k, name.at, "CELL_FIELD", "unknown cell",
              "use a field of this cell signature");
    arg = check(k, s, t->as.operation.arg, key_type(k, p->bound));
    if (p->shape == RULES) {
        Code *item = operation(k, F_SINGLETON, arg, NULL, NULL);
        result = operation(k, F_UNION, item, h.code, NULL);
    } else {
        result = operation(k, op, constant(k, h.type->a), h.code, arg);
    }
    return (Judgement){result, h.type};
}

Judgement history_call(Kernel *k, Builtin fn, Call *call)
{
    Scope *s = call->scope;
    Judgement x;
    Schema *p;
    Code *y, *result = NULL;
    Value *type;
    if (fn == B_RULES)
        return as_type(k, make_schema(k, RULES, NULL, NULL, capacity(k, call->x)));
    if (fn == B_TRACE)
        return trace_type(k, call);
    if (fn == B_EMPTY)
        return nil_cell(k, call);
    x = infer(k, s, call->x);
    p = schema_of(x.type);
    if (fn == B_APPEND) {
        if (!p || (p->shape != CELLS && p->shape != RULES && p->shape != TRACES))
            not_history(k, call->at);
        y = check(k, s, call->y, x.type);
        if (p->shape == CELLS)
            result = cell_append(k, p, x.code, y);
        else if (p->shape == RULES)
            result = operation(k, F_UNION, x.code, y, NULL);
        else
            result = operation(k, F_APPEND, constant(k, x.type->a), x.code, y);
        return (Judgement){result, x.type};
    }
    if (!p || p->shape != (fn == B_MEMBER ? RULES : TRACES))
        mismatch(k, call->x->at);
    y = check(k, s, call->y, key_type(k, p->bound));
    if (fn == B_MEMBER) {
        type = quotient(k, make_schema(k, LOGICAL, NULL, NULL, 0));
        result = operation(k, F_MEMBER, x.code, y, NULL);
    } else {
        type = set_type(k, p->bound);
        result = operation(k, F_BEFORE, x.code, y, NULL);
    }
    return (Judgement){result, type};
}

/* For a word h keep starts, finishes and observed pairs. Appending a
   start sees just its declared inputs in the finished set so far. */
static Summary step(Schema *p, Summary h, unsigned key, int start)
{
    if (start) {
        h.starts |= 1u << key;
        h.seen[key] |= h.finishes & p->inputs[key];
    } else {
        h.finishes |= 1u << key;
    }
    return h;
}

static Summary concatenate(Kernel *k, Schema *p, Summary left, Summary right)
{
    unsigned i;
    for (i = 0; i < p->bound; ++i) {
        spend(k);
        left.seen[i] |= right.seen[i];
        if (right.starts & (1u << i))
            left.seen[i] |= left.finishes & p->inputs[i];
    }
    left.starts |= right.starts;
    left.finishes |= right.finishes;
    return left;
}

static Value *read_set(Kernel *k, unsigned mask)
{
    Value *set = empty(k);
    unsigned i;
    for (i = 0; i < TRACE_BOUND; ++i) {
        spend(k);
        if (mask & (1u << i)) {
            Value *x = node_value(k, F_SINGLETON, number_value(k, i), NULL, NULL);
            set = reduce_finite(k, F_UNION, x, set, NULL);
        }
    }
    return set;
}

static int identity(Value *v)
{
    return is_literal(v, L_SUMMARY) && !v->literal->summary->starts &&
           !v->literal->summary->finishes;
}

/* A bound trace can have a known word on either side. Associate to
   the right and merge adjacent known words. Never move an event
   across an unknown history. */
static Value *append_trace(Kernel *k, Value *code, Value *x, Value *y)
{
    if (identity(x))
        return y;
    if (identity(y))
        return x;
    if (is_literal(x, L_SUMMARY) && is_literal(y, L_SUMMARY))
        return summary(k, concatenate(k, code->literal->schema,
                                      *x->literal->summary, *y->literal->summary));
    if (is_op(x, F_APPEND)) {
        Value *tail = reduce_finite(k, F_APPEND, code, x->c, y);
        return reduce_finite(k, F_APPEND, code, x->b, tail);
    }
    if (is_literal(x, L_SUMMARY) && is_op(y, F_APPEND) && is_literal(y->b, L_SUMMARY)) {
        Value *head = reduce_finite(k, F_APPEND, code, x, y->b);
        return reduce_finite(k, F_APPEND, code, head, y->c);
    }
    return NULL;
}

Value *history_reduce(Kernel *k, Operation op, Value *a, Value *b, Value *c)
{
    if (op == F_UNION) {
        if (is_op(a, F_EMPTY))
            return b;
        if (is_op(b, F_EMPTY))
            return a;
    } else if (op == F_MEMBER) {
        int found = member(k, a, b);
        if (found >= 0)
            return number_value(k, (unsigned)found);
    } else if (op == F_BEFORE && is_literal(a, L_SUMMARY) && is_literal(b, L_NUMBER)) {
        unsigned key = bounded(k, b->literal->number->digits, TRACE_BOUND - 1);
        if (key < TRACE_BOUND)
            return read_set(k, a->literal->summary->seen[key]);
    } else if (op == F_START || op == F_FINISH) {
        Schema *p = a->literal->schema;
        Value *event;
        if (is_literal(c, L_NUMBER)) {
            unsigned key = bounded(k, c->literal->number->digits, TRACE_BOUND - 1);
            if (key >= p->bound)
                return NULL;
            if (is_literal(b, L_SUMMARY))
                return summary(k, step(p, *b->literal->summary, key, op == F_START));
            event = summary(k, step(p, (Summary){0}, key, op == F_START));
        } else {
            if (identity(b))
                return NULL;
            event = node_value(k, op, a, history_unit(k, p), c);
        }
        return reduce_finite(k, F_APPEND, a, b, event);
    } else if (op == F_APPEND) {
        return append_trace(k, a, b, c);
    }
    return NULL;
}

/* Count only reachable summaries. In particular, arbitrary sets of
   pairs need not arise from a word. A collision checks the full summary. */
enum { TRACE_COUNT_MAX = 1024 };

static unsigned slot_for(Kernel *k, unsigned short *slot, unsigned size,
                         Summary *states, Summary x)
{
    unsigned i, h = x.starts * 257u + x.finishes;
    for (i = 0; i < TRACE_BOUND; ++i)
        h = (h ^ x.seen[i]) * 16777619u;
    h = (h ^ (h >> 16)) % size;
    while (slot[h] && memcmp(&x, &states[slot[h] - 1], sizeof(x))) {
        spend(k);
        h = (h + 1) % size;
    }
    return h;
}

static unsigned trace_order(Kernel *k, Schema *p, Summary *states, unsigned limit)
{
    unsigned size = 2 * limit;
    unsigned short *slot = finite_space(k, size * sizeof(*slot));
    unsigned i, j, n = 1;
    slot[slot_for(k, slot, size, states, states[0])] = 1;
    for (i = 0; i < n; ++i) {
        for (j = 0; j < 2 * p->bound; ++j) {
            Summary x = step(p, states[i], j / 2, j % 2);
            unsigned h = slot_for(k, slot, size, states, x);
            spend(k);
            if (!slot[h]) {
                if (n == limit)
                    return 0;
                states[n++] = x;
                slot[h] = n;
            }
        }
    }
    return n;
}

unsigned trace_size(Kernel *k, Schema *p)
{
    unsigned i;
    Summary *states;
    if (p->order_size && p->order_size <= ALPHABET_BOUND)
        return p->order_size;
    for (i = 0; i < p->bound && !p->inputs[i]; ++i)
        spend(k);
    if (i == p->bound)
        return 1u << (2 * p->bound);
    states = finite_space(k, TRACE_COUNT_MAX * sizeof(Summary));
    return trace_order(k, p, states, TRACE_COUNT_MAX);
}

unsigned history_width(Kernel *k, Schema *p)
{
    if (p->shape == RULES)
        return p->bound <= 6 ? 1u << p->bound : ALPHABET_BOUND + 1;
    /* Even without inputs all 4^n pairs of event sets can occur. */
    if (p->bound > 3)
        return ALPHABET_BOUND + 1;
    if (!p->order) {
        p->order = finite_space(k, ALPHABET_BOUND * sizeof(Summary));
        p->order_size = trace_order(k, p, p->order, ALPHABET_BOUND);
        if (!p->order_size)
            p->order_size = ALPHABET_BOUND + 1;
    }
    return p->order_size;
}

int history_rank(Kernel *k, Schema *p, Value *v)
{
    unsigned i, n = history_width(k, p);
    if (n > ALPHABET_BOUND)
        return -1;
    if (p->shape == RULES) {
        unsigned rank = 0;
        for (i = 0; i < p->bound; ++i) {
            int set = member(k, v, number_value(k, i));
            if (set < 0)
                return -1;
            rank |= (unsigned)set << i;
        }
        return (int)rank;
    }
    if (is_literal(v, L_SUMMARY)) {
        for (i = 0; i < n; ++i) {
            spend(k);
            if (!memcmp(v->literal->summary, p->order + i, sizeof(Summary)))
                return (int)i;
        }
    }
    return -1;
}

Value *history_unrank(Kernel *k, Schema *p, unsigned rank)
{
    if (p->shape == RULES)
        return read_set(k, rank);
    if (rank >= history_width(k, p) || rank >= ALPHABET_BOUND)
        exhausted(k);
    return summary(k, p->order[rank]);
}
