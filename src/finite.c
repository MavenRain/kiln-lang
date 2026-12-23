#include "finite.h"

#include <stdlib.h>
#include <string.h>

/* Variable size objects share the lifetime and error path of the kernel.
   The byte limit includes each allocation header. */
struct FiniteBlock {
    FiniteBlock *next;
};

void *finite_space(Kernel *k, size_t size)
{
    FiniteBlock *block;
    size_t n;
    if (size > FINITE_BYTES - sizeof(*block))
        exhausted(k);
    size += sizeof(*block);
    if (size > FINITE_BYTES - k->finite_bytes)
        exhausted(k);
    for (n = 0; n < size; n += 64)
        spend(k);
    block = calloc(1, size);
    if (!block)
        exhausted(k);
    k->finite_bytes += size;
    block->next = k->blocks;
    k->blocks = block;
    return block + 1;
}

void release_finite(Kernel *k)
{
    while (k->blocks) {
        FiniteBlock *block = k->blocks;
        k->blocks = block->next;
        free(block);
    }
}

int text_same(Text x, Text y)
{
    return x.len == y.len && (!x.len || !memcmp(x.data, y.data, x.len));
}

int named(Text x, const char *word)
{
    return text_same(x, (Text){word, strlen(word)});
}

/* All callers have small maxima. The sentinel max + 1 is outside
   the range. Do not depend on machine integer wrap. */
unsigned bounded(Kernel *k, Text digits, unsigned max)
{
    size_t i;
    unsigned n = 0;
    for (i = 0; i < digits.len; ++i) {
        unsigned d = digits.data[i] - '0';
        spend(k);
        if (n > max / 10 || (n == max / 10 && d > max % 10))
            return max + 1;
        n = 10 * n + d;
    }
    return n;
}

unsigned capacity(Kernel *k, Term *t)
{
    if (t->form == ATOM && t->as.atom.kind == NUMBER) {
        unsigned n = bounded(k, t->as.atom.text, CAPACITY_BOUND);
        if (n <= CAPACITY_BOUND)
            return n;
    }
    fault(k, t->at, "FINITE_BOUND", "invalid capacity",
          "use a decimal capacity from 0 to 65535");
    return 0;
}

Value *literal(Kernel *k, LiteralKind kind)
{
    Value *v = &cell(k)->value;
    v->op = K_LITERAL;
    v->key = kind;
    v->literal = finite_space(k, sizeof(Literal));
    return v;
}

int is_literal(Value *v, LiteralKind kind)
{
    return v && v->op == K_LITERAL && v->key == (unsigned)kind;
}

int is_op(Value *v, Operation op)
{
    return v && v->op == K_FINITE && v->key == (unsigned)op;
}

Value *node_value(Kernel *k, Operation op, Value *a, Value *b, Value *c)
{
    Value *v = &cell(k)->value;
    v->op = K_FINITE;
    v->key = op;
    v->a = a;
    v->b = b;
    v->c = c;
    return v;
}

Code *operation(Kernel *k, Operation op, Code *a, Code *b, Code *c)
{
    Code *e = code(k, K_FINITE, a, b);
    e->key = op;
    e->c = c;
    return e;
}

Code *constant(Kernel *k, Value *v)
{
    Code *e = code(k, K_GLOBAL, NULL, NULL);
    e->global = v;
    return e;
}

Value *number_value(Kernel *k, unsigned n)
{
    Value *v = literal(k, L_NUMBER);
    v->literal->number = natural(k, n);
    return v;
}

Value *presentation(Kernel *k, Schema *schema)
{
    Value *v = literal(k, L_PRESENTATION);
    v->literal->schema = schema;
    return v;
}

Value *quotient(Kernel *k, Schema *schema)
{
    return node_value(k, F_QUOT, presentation(k, schema), NULL, NULL);
}

Schema *schema_of(Value *type)
{
    if (is_op(type, F_QUOT) && is_literal(type->a, L_PRESENTATION))
        return type->a->literal->schema;
    return NULL;
}

Schema *need_schema(Kernel *k, Position at, Value *type)
{
    Schema *schema = schema_of(type);
    if (!schema)
        fault(k, at, "FINITE_TYPE", "expected a finite quotient",
              "give a concrete finite data type");
    return schema;
}

Schema *alphabet(Kernel *k, Scope *s, Term *t)
{
    Judgement j = formation(k, s, t);
    return need_schema(k, t->at, eval(k, j.code, environment(s)));
}

Judgement known(Kernel *k, Value *v, Value *type)
{
    return (Judgement){constant(k, v), type};
}

Judgement as_type(Kernel *k, Schema *schema)
{
    return known(k, quotient(k, schema), universe_value(k, 0));
}

void mismatch(Kernel *k, Position at)
{
    fault(k, at, "TYPE_MISMATCH", "type mismatch",
          "check the annotation and the argument types");
}

Schema *expect_shape(Kernel *k, Call *call, Shape shape)
{
    Schema *p = schema_of(call->expected);
    if (!p || p->shape != shape)
        mismatch(k, call->at);
    return p;
}

Judgement finite_number(Kernel *k, Token token, Value *expected)
{
    Schema *p = schema_of(expected);
    Value *v;
    if (!p || (p->shape != INDEXED && p->shape != CARRIER) ||
        p->count->form != DECIMAL)
        mismatch(k, token.at);
    v = literal(k, L_NUMBER);
    v->literal->number = decimal_count(k, token.at, token.text);
    if (!decimal_less(v->literal->number->digits, p->count->digits))
        fault(k, token.at, "FINITE_INDEX", "index outside the finite type",
              "use a numeral below the capacity");
    return known(k, v, expected);
}

int same_schema(Kernel *k, Schema *a, Schema *b)
{
    int same;
    if (a == b)
        return 1;
    if (!a || !b || a->shape != b->shape || a->bound != b->bound)
        return 0;
    enter(k);
    switch (a->shape) {
    case INDEXED:
        same = count_equal(k, a->count, b->count);
        break;
    case CARRIER:
        same = same_monoid(k, a->monoid, b->monoid);
        break;
    case CELLS:
    case COCELLS:
        same = same_monoid(k, a->monoid, b->monoid) &&
               same_fields(k, a->fields, b->fields);
        break;
    case TRACES:
        same = !memcmp(a->inputs, b->inputs, TRACE_BOUND);
        break;
    case BUILDS:
        same = !memcmp(a->inputs, b->inputs, TRACE_BOUND) &&
               same_schema(k, a->a, b->a) &&
               ((!a->fields && !b->fields) ||
                (a->fields && b->fields && text_same(a->fields->name, b->fields->name)));
        break;
    default:
        same = same_schema(k, a->a, b->a) && same_schema(k, a->b, b->b);
        break;
    }
    leave(k);
    return same;
}

static int same_literal(Kernel *k, Value *a, Value *b)
{
    Literal *x = a->literal, *y = b->literal;
    switch (a->key) {
    case L_PRESENTATION: return same_schema(k, x->schema, y->schema);
    case L_MONOID: return same_monoid(k, x->monoid, y->monoid);
    case L_NUMBER: return text_same(x->number->digits, y->number->digits);
    case L_COLUMN: return same_fields(k, x->column, y->column);
    case L_SUMMARY: return !memcmp(x->summary, y->summary, sizeof(Summary));
    case L_LABEL: return text_same(*x->label, *y->label);
    }
    return 0;
}

static int same_part(Kernel *k, Value *a, Value *b)
{
    return a == b || (a && b && equal(k, a, b));
}

int finite_equal(Kernel *k, Value *a, Value *b)
{
    if (is_op(a, F_UNION) || is_op(b, F_UNION))
        return set_equal(k, a, b);
    if (a->op != b->op || a->key != b->key)
        return 0;
    if (a->op == K_LITERAL)
        return same_literal(k, a, b);
    if (is_op(a, F_PUT))
        return map_equal(k, a, b);
    return same_part(k, a->a, b->a) && same_part(k, a->b, b->b) &&
           same_part(k, a->c, b->c);
}

/* Return a neutral operation if no rule applies. The operands remain
   visible to quote, eval and the checks on dependent faces. */
Value *reduce_finite(Kernel *k, unsigned op, Value *a, Value *b, Value *c)
{
    Value *v = NULL;
    enter(k);
    if (op == F_DESCRIBE && is_op(a, F_QUOT))
        v = a->a;
    else if (op == F_MONOID_OF && is_literal(a, L_PRESENTATION))
        v = monoid_value(k, image_monoid(k, a->literal->schema));
    else if (op == F_SIZE_CODE && is_literal(a, L_PRESENTATION))
        v = presentation(k, index_schema(k, a->literal->schema->count));
    else if (op == F_SIZE_CODE && is_op(a, F_SIZE_CODE))
        v = a;
    else if (op >= F_PAIR && op <= F_BRANCH)
        v = data_reduce(k, op, a, b, c);
    else if (op >= F_TIMES && op <= F_NEXT)
        v = table_reduce(k, op, a, b, c);
    else if (op >= F_EMPTY && op <= F_BEFORE)
        v = history_reduce(k, op, a, b, c);
    else if (op >= F_ACTIONS)
        v = build_reduce(k, op, a, b, c);
    if (!v)
        v = node_value(k, op, a, b, c);
    leave(k);
    return v;
}

typedef struct {
    const char *name;
    Builtin fn;
    unsigned arguments;
} FormInfo;

static const FormInfo forms[] = {
    {"Presentation", B_PRESENTATION, 0}, {"Monoid", B_MONOID, 0},
    {"describe", B_DESCRIBE, 1}, {"monoidOf", B_MONOID_OF, 1},
    {"carrier", B_CARRIER, 1},
    {"Tw", B_TW, 1}, {"oneOf", B_ONE, 1}, {"times", B_TIMES, 3},
    {"act", B_ACT, 3}, {"classes", B_CLASSES, 1}, {"digits", B_DIGITS, 1},
    {"Unit", B_UNIT_TYPE, 0}, {"Bool", B_BOOL, 0}, {"unit", B_UNIT, 0},
    {"false", B_FALSE, 0}, {"true", B_TRUE, 0},
    {"Sum", B_SUM, 2}, {"Prod", B_PROD, 2}, {"Option", B_OPTION, 1},
    {"List", B_LIST, 2}, {"Bytes", B_BYTES, 1}, {"Word256", B_WORD, 0},
    {"Map", B_MAP, 2}, {"inl", B_INL, 1}, {"inr", B_INR, 1},
    {"pair", B_PAIR, 2}, {"first", B_FIRST, 1}, {"second", B_SECOND, 1},
    {"none", B_NONE, 0}, {"some", B_SOME, 1}, {"nil", B_NIL, 0},
    {"cons", B_CONS, 2}, {"blank", B_BLANK, 0}, {"put", B_PUT, 3},
    {"get", B_GET, 2}, {"nilCell", B_EMPTY, 1}, {"append", B_APPEND, 2},
    {"fold", B_FOLD, 1}, {"unfold", B_UNFOLD, 2},
    {"RuleSet", B_RULES, 1}, {"Trace", B_TRACE, 2}, {"member", B_MEMBER, 2},
    {"before", B_BEFORE, 2}
};

static const FormInfo *form_info(Text name)
{
    size_t i;
    for (i = 0; i < sizeof(forms) / sizeof(forms[0]); ++i) {
        if (named(name, forms[i].name))
            return &forms[i];
    }
    return NULL;
}

int finite_name(Text name)
{
    return form_info(name) != NULL || build_name(name);
}

static Judgement prelude(Kernel *k, Scope *s, Term *t, Value *expected)
{
    Term *head = t->form == APPLY ? t->as.app.head : t;
    const FormInfo *info = form_info(head->as.atom.text);
    Arg *arg = t->form == APPLY ? t->as.app.first : NULL;
    Call call = {s, t->at, expected, NULL, NULL, NULL};
    Term **args[] = {&call.x, &call.y, &call.z};
    unsigned i;
    Builtin fn;
    if (!info)
        return build_term(k, s, t, expected);
    fn = info->fn;
    for (i = 0; arg && i < info->arguments; ++i, arg = arg->next)
        *args[i] = arg->term;
    if (arg || i != info->arguments)
        fault(k, t->at, "FINITE_ARGS", "wrong number of arguments",
              "give all arguments of the finite operation");
    if (fn == B_PRESENTATION || fn == B_MONOID) {
        Operation op = fn == B_PRESENTATION ? F_PRESENTATION : F_MONOID;
        return known(k, node_value(k, op, NULL, NULL, NULL), universe_value(k, 1));
    }
    if (fn == B_MONOID_OF) {
        Value *sort = node_value(k, F_PRESENTATION, NULL, NULL, NULL);
        Code *p = check(k, s, call.x, sort);
        return (Judgement){operation(k, F_MONOID_OF, p, NULL, NULL),
                           node_value(k, F_MONOID, NULL, NULL, NULL)};
    }
    if (fn == B_DESCRIBE || fn == B_CLASSES) {
        Judgement q = formation(k, s, call.x);
        Value *type = eval(k, q.code, environment(s));
        Code *p;
        if (!is_op(type, F_QUOT))
            need_schema(k, call.x->at, type);
        p = operation(k, F_DESCRIBE, q.code, NULL, NULL);
        if (fn == B_DESCRIBE)
            return (Judgement){p, node_value(k, F_PRESENTATION, NULL, NULL, NULL)};
        p = operation(k, F_SIZE_CODE, p, NULL, NULL);
        return (Judgement){operation(k, F_QUOT, p, NULL, NULL), universe_value(k, 0)};
    }
    if (fn == B_DIGITS) {
        Schema *p = alphabet(k, s, call.x);
        if (p->shape != INDEXED)
            fault(k, t->at, "COUNT_EXPECT", "expected an ordinal size",
                  "use digits on classes Q");
        return as_type(k, index_schema(k, to_digits(k, t->at, p->count)));
    }
    if ((fn >= B_CARRIER && fn <= B_ACT) || fn == B_FOLD || fn == B_UNFOLD)
        return table_call(k, fn, &call);
    if (fn == B_EMPTY || fn == B_APPEND || fn >= B_RULES)
        return history_call(k, fn, &call);
    return data_call(k, fn, &call);
}

Judgement finite_term(Kernel *k, Scope *s, Term *t, Value *expected)
{
    switch (t->form) {
    case FINITE:
        return as_type(k, index_schema(k, decimal_count(k, t->at, t->as.number)));
    case MONOID_TERM:
    case PRESENT_TERM:
    case QUOTIENT:
    case OBSERVE_TERM:
        return table_term(k, s, t);
    case PUSH_TERM:
        return history_push(k, s, t);
    case SELECT_TERM:
        return selection(k, s, t, expected);
    default:
        return prelude(k, s, t, expected);
    }
}
