#include "build.h"

#include <stdlib.h>
#include <string.h>

/* Every allocation belongs to the file. A refusal unwinds to its one
   cleanup point. No binding or count is published before its check. */
void fault(Kernel *k, Position at, const char *code,
           const char *message, const char *hint)
{
    refuse(k->file, at, code, message, hint);
    longjmp(k->stop, 1);
}

void exhausted(Kernel *k)
{
    fault(k, k->start, "CHECK_FUEL", "kernel limit reached",
          "simplify the item or split the work");
}

void spend(Kernel *k)
{
    if (!k->fuel)
        exhausted(k);
    --k->fuel;
}

void enter(Kernel *k)
{
    spend(k);
    if (k->depth == CHECK_DEPTH)
        exhausted(k);
    ++k->depth;
}

void leave(Kernel *k)
{
    --k->depth;
}

Cell *cell(Kernel *k)
{
    spend(k);
    if (k->used == FILE_CELLS)
        exhausted(k);
    return &k->cells[k->used++];
}

static unsigned number(Kernel *k, Position at, Text digits, unsigned max)
{
    size_t i;
    unsigned n = 0;
    for (i = 0; i < digits.len; ++i) {
        unsigned d = digits.data[i] - '0';
        spend(k);
        if (n > max / 10 || (n == max / 10 && d > max % 10)) {
            if (max == 1)
                fault(k, at, "INTERVAL_END", "invalid interval end", "use 0 or 1");
            fault(k, at, "LEVEL_RANGE", "universe level exceeds 65535",
                  "use a level from 0 to 65535");
        }
        n = n * 10 + d;
    }
    return n;
}

Value *end_value(Kernel *k, Token token)
{
    return number(k, token.at, token.text, 1) ? &k->one : &k->zero;
}

static int same_name(Text a, Text b)
{
    return a.len == b.len && !memcmp(a.data, b.data, a.len);
}

static Global **global_slot(Kernel *k, Text name)
{
    size_t i;
    unsigned hash = 0;
    Global **slot;
    for (i = 0; i < name.len; ++i) {
        spend(k);
        hash = hash * 33u + (unsigned char)name.data[i];
    }
    slot = &k->names[hash % BUCKETS];
    while (*slot) {
        spend(k);
        if (same_name((*slot)->name, name))
            break;
        slot = &(*slot)->next;
    }
    return slot;
}

Judgement declared(Kernel *k, Scope *s, Token name)
{
    Global *g;
    Code *e;
    for (; s; s = s->outer) {
        spend(k);
        if (same_name(s->name, name.text))
            return (Judgement){reference(k, s->env->key), s->type};
    }
    if (name.link && k->links)
        g = k->links[name.link - 1];
    else
        g = k->links ? NULL : *global_slot(k, name.text);
    if (!g)
        return (Judgement){0};
    e = code(k, K_GLOBAL, NULL, NULL);
    e->global = g->value;
    e->key = name.link;
    return (Judgement){e, g->type};
}

Judgement lookup(Kernel *k, Scope *s, Token name)
{
    Judgement j = declared(k, s, name);
    if (!j.code)
        fault(k, name.at, "NAME_UNKNOWN", "unknown name",
              "use a local name or an earlier declaration");
    return j;
}

Scope *bind_local(Kernel *k, Scope *s, Text name, Code *domain,
                  Value *type, Code *definition)
{
    Scope *local = &cell(k)->scope;
    Env *env = environment(s);
    unsigned key = ++k->fresh;
    Value *arg = definition ? eval(k, definition, env) : neutral(k, key, type);
    local->name = name;
    local->domain = domain;
    local->type = type;
    local->definition = definition;
    local->outer = s;
    local->env = extend(k, env, key, arg);
    return local;
}

void require_type(Kernel *k, Position at, Value *actual, Value *expected)
{
    if (!equal(k, actual, expected))
        fault(k, at, "TYPE_MISMATCH", "type mismatch",
              "check the annotation and the argument types");
}

Judgement formation(Kernel *k, Scope *s, Term *t)
{
    Judgement j = infer(k, s, t);
    if (j.type->op != K_TYPE)
        fault(k, t->at, "TYPE_EXPECT", "expected a type",
              "use a term whose type is a universe");
    return j;
}

static Judgement elaborate(Kernel *k, Scope *s, Term *t, Value *expected);

static Judgement pi_type(Kernel *k, Scope *s, Term *t)
{
    Judgement domain = formation(k, s, t->as.binder.domain);
    Value *type = eval(k, domain.code, environment(s));
    Scope *local = bind_local(k, s, t->as.binder.name, domain.code, type, NULL);
    Judgement range = formation(k, local, t->as.binder.body);
    Code *pi = binder_code(k, K_PI, local->env->key, domain.code, range.code);
    Value *sort = domain.type->key > range.type->key ? domain.type : range.type;
    return (Judgement){pi, sort};
}

static Judgement function(Kernel *k, Scope *s, Term *t, Value *expected)
{
    Judgement domain = formation(k, s, t->as.binder.domain);
    Value *type = eval(k, domain.code, environment(s));
    Scope *local;
    Code *fn, *body;
    if (expected && expected->op == K_PI)
        require_type(k, t->as.binder.domain->at, type, expected->a);
    local = bind_local(k, s, t->as.binder.name, domain.code, type, NULL);
    if (expected && expected->op == K_PI) {
        Value *range = apply(k, expected, local->env->value);
        body = check(k, local, t->as.binder.body, range);
    } else {
        Judgement j = infer(k, local, t->as.binder.body);
        Code *range = quote(k, j.type);
        Code *pi = binder_code(k, K_PI, local->env->key, domain.code, range);
        expected = eval(k, pi, environment(s));
        body = j.code;
    }
    fn = binder_code(k, K_FUN, local->env->key, domain.code, body);
    return (Judgement){fn, expected};
}

static Judgement local_definition(Kernel *k, Scope *s, Term *t, Value *expected)
{
    Judgement domain = formation(k, s, t->as.local.type);
    Value *type = eval(k, domain.code, environment(s));
    Code *rhs = check(k, s, t->as.local.value, type);
    Scope *local = bind_local(k, s, t->as.local.name, domain.code, type, rhs);
    Judgement body = elaborate(k, local, t->as.local.body, expected);
    body.code = binder_code(k, K_LET, local->env->key, rhs, body.code);
    return body;
}

/* A Pi closure does not depend on an argument that has no occurrence
   in its range. Binder keys are fresh. K_GLOBAL denotes closed code. */
static int mentions(Kernel *k, Code *e, unsigned key)
{
    int used;
    if (!e)
        return 0;
    enter(k);
    used = (e->op == K_VAR && e->key == key) ||
           mentions(k, e->a, key) || mentions(k, e->b, key) || mentions(k, e->c, key);
    leave(k);
    return used;
}

static Judgement application(Kernel *k, Scope *s, Term *t, Value *expected)
{
    Term *head = t->as.app.head;
    Judgement fn;
    Arg *arg;
    if (head->form == ATOM && head->as.atom.kind == NAME &&
        finite_name(head->as.atom.text)) {
        fn = declared(k, s, head->as.atom);
        if (!fn.code)
            return finite_term(k, s, t, expected);
    } else {
        fn = infer(k, s, head);
    }
    for (arg = t->as.app.first; arg; arg = arg->next) {
        Code *x;
        Value *actual;
        spend(k);
        if (fn.type->op != K_PI)
            fault(k, t->at, "NOT_FUNCTION", "expected a function",
                  "apply a term with a Pi type");
        x = check(k, s, arg->term, fn.type->a);
        if (k->links && !k->inspected && !mentions(k, fn.type->body, fn.type->key)) {
            /* The argument was checked, including any conversions in x.
               Only its evaluation for this unused substitution is irrelevant. */
            actual = eval(k, x, environment(s));
            k->inspected = 0;
        } else {
            actual = eval(k, x, environment(s));
        }
        fn.type = apply(k, fn.type, actual);
        fn.code = code(k, K_APP, fn.code, x);
    }
    return fn;
}

static Judgement atom(Kernel *k, Scope *s, Term *t, Value *expected)
{
    Token token = t->as.atom;
    switch (token.kind) {
    case NAME:
        if (finite_name(token.text)) {
            Judgement j = declared(k, s, token);
            return j.code ? j : finite_term(k, s, t, expected);
        }
        return lookup(k, s, token);
    case NUMBER:
        if (expected && expected->op == K_FINITE)
            return finite_number(k, token, expected);
        return (Judgement){quote(k, end_value(k, token)), &k->interval};
    case INTERVAL:
        return (Judgement){quote(k, &k->interval), universe_value(k, 0)};
    case REFL:
        return reflection(k, t, expected);
    case STRING:
        fault(k, t->at, "NOT_YET", "string term has no type",
              "use a string as an import path or a literal argument of a build operation");
        break;
    default:
        if (token.link)
            return lookup(k, s, token);
        fault(k, t->at, "IMPORT_MISSING", "missing import or reference",
              "check the path, module, selection or hash");
    }
    return (Judgement){0};
}

static Judgement term(Kernel *k, Scope *s, Term *t, Value *expected)
{
    Code *a, *b;
    unsigned level;
    switch (t->form) {
    case ATOM:
        return atom(k, s, t, expected);
    case UNIVERSE:
        level = number(k, t->at, t->as.number, 65535);
        a = code(k, K_TYPE, NULL, NULL);
        a->key = level;
        return (Judgement){a, universe_value(k, level + 1)};
    case PI:
    case FUNCTION:
        return pi_type(k, s, t);
    case LAMBDA:
        return function(k, s, t, expected);
    case APPLY:
        return application(k, s, t, expected);
    case LET_TERM:
        return local_definition(k, s, t, expected);
    case MEET_TERM:
    case JOIN_TERM:
        a = check(k, s, t->as.interval.left, &k->interval);
        b = check(k, s, t->as.interval.right, &k->interval);
        a = code(k, t->form == MEET_TERM ? K_MEET : K_JOIN, a, b);
        return (Judgement){a, &k->interval};
    case SIMPLE_PATH:
    case DEPENDENT_PATH:
        return path_type(k, s, t);
    case LINE_TERM:
        return line_term(k, s, t, expected);
    case AT_TERM:
        return projection(k, s, t);
    case TRANSPORT_TERM:
        return transport(k, s, t);
    case HCOMP_TERM:
        return composition(k, s, t);
    case FINITE:
    case QUOTIENT:
    case PRESENT_TERM:
    case MONOID_TERM:
    case PUSH_TERM:
    case SELECT_TERM:
    case OBSERVE_TERM:
        return finite_term(k, s, t, expected);
    }
    return (Judgement){0};
}

static Judgement elaborate(Kernel *k, Scope *s, Term *t, Value *expected)
{
    Judgement j;
    enter(k);
    j = term(k, s, t, expected);
    if (expected)
        require_type(k, t->at, j.type, expected);
    leave(k);
    return j;
}

Judgement infer(Kernel *k, Scope *s, Term *t)
{
    return elaborate(k, s, t, NULL);
}

Code *check(Kernel *k, Scope *s, Term *t, Value *expected)
{
    return elaborate(k, s, t, expected).code;
}

static Global *declaration(Kernel *k, Item *item)
{
    File *file = k->file;
    Kind kind = item->start.kind;
    Global **slot, *g;
    Value *type;
    Schema *schema;
    int bounded_test;
    Code *body, *annotation = NULL;
    k->start = item->start.at;
    k->action_at = (Position){0};
    k->fuel = ITEM_FUEL;
    if (kind == IMPORT)
        fault(k, item->as.import.source.at, "IMPORT_MISSING", "missing import or reference",
              "check the path, module, selection or hash");
    file->current = item->name;
    slot = k->links ? NULL : global_slot(k, item->name);
    if (slot && *slot)
        fault(k, k->start, "NAME_DUPLICATE", "duplicate declaration",
              "choose a new top level name");
    if (kind == TEST)
        type = quotient(k, make_schema(k, LOGICAL, NULL, NULL, 0));
    else {
        annotation = formation(k, NULL, item->as.decl.type).code;
        type = eval(k, annotation, NULL);
    }
    schema = schema_of(type);
    if ((kind == TOOL || kind == RULE || kind == TARGET) && !build_item_type(kind, schema))
        fault(k, item->as.decl.type->at, "BUILD_TYPE", "wrong build item type",
              "give Tool for tool, Rule for rule or Graph for target");
    if (kind == PROVE && !build_item_type(kind, schema))
        fault(k, item->as.decl.type->at, "AIR_TYPE", "expected a graph for prove",
              "give a bounded Graph type");
    bounded_test = kind == TEST || (kind == CONTRACT && schema &&
                                    schema->shape == LOGICAL);
    if (kind == CONTRACT && !bounded_test && type->op != K_PATH)
        fault(k, item->as.decl.type->at, "CONTRACT_TYPE", "invalid contract type",
              "give Bool, Path or PathP");
    if (kind == LAW && type->op != K_PATH)
        fault(k, item->as.decl.type->at, "LAW_TYPE", "expected a path for a law",
              "give a Path or PathP type");
    /* Track reads during checking only. Reading a value to compute
       a conversion can make a judgement depend on more than a type. */
    k->inspected = 0;
    body = check(k, NULL, item->as.decl.body, type);
    k->independent = !k->inspected;
    g = &cell(k)->global;
    g->name = item->name;
    g->type = type;
    g->annotation = annotation;
    g->body = body;
    g->value = eval(k, body, NULL);
    if (file->plan && !file->plan->effect &&
        kind == (file->plan->circuit ? PROVE : TARGET))
        capture_target(k, item, g);
    if (kind == DEF && file->plan && file->plan->effect)
        capture_effect(k, item, g);
    if (bounded_test && !equal(k, g->value, number_value(k, 1)))
        fault(k, item->as.decl.body->at, "TEST_FALSE", "test did not give true",
              "check the Bool expression and its inputs");
    if (kind == PROVE) {
        unsigned rows = circuit_rows(k, item, g);
        k->independent = 0;
        if (rows > (unsigned)-1 - file->circuit_rows)
            exhausted(k);
        file->circuit_rows += rows;
    }
    if (slot)
        *slot = g;
    if (bounded_test)
        ++file->tests;
    ++file->typed;
    if (kind == LAW)
        ++file->laws;
    file->current = (Text){0};
    return g;
}

Kernel *kernel_new(File *file)
{
    Kernel *k = calloc(1, sizeof(*k));
    if (!k) {
        refuse(file, (Position){1, 1}, "CHECK_FUEL", "kernel limit reached",
               "simplify the item or split the work");
        return NULL;
    }
    k->file = file;
    k->interval.op = K_I;
    k->zero.op = K_ZERO;
    k->one.op = K_ONE;
    return k;
}

void kernel_free(Kernel *k)
{
    if (k)
        release_finite(k);
    free(k);
}

/* Resolved tokens point into one checked dependency vector. Ordinary
   files without imports use the same judgement with a local name map. */
Global *check_resolved(Kernel *k, File *file, Item *item, Global **links)
{
    k->file = file;
    k->links = links;
    k->depth = 0;
    if (setjmp(k->stop))
        return NULL;
    return declaration(k, item);
}

void check_file(File *file)
{
    Kernel *k;
    if (!file->items)
        return;
    k = kernel_new(file);
    if (!k) {
        keep_diagnostic(file);
        return;
    }
    if (!setjmp(k->stop)) {
        Item *item;
        for (item = file->items; item; item = item->next)
            declaration(k, item);
    }
    keep_diagnostic(file);
    kernel_free(k);
}
