#include "kernel.h"

/* Return the code of the family and the sort of each fibre. */
static Judgement family(Kernel *k, Scope *s, Term *t)
{
    Judgement f = infer(k, s, t);
    Value *range = NULL;
    if (f.type->op == K_PI && f.type->a->op == K_I)
        range = apply(k, f.type, fresh(k, &k->interval));
    if (!range || range->op != K_TYPE)
        fault(k, t->at, "PATH_FAMILY", "expected a family of types",
              "give a function from I to a universe");
    return (Judgement){f.code, range};
}

static Code *abstract_i(Kernel *k, Op op, unsigned key, Code *body)
{
    Code *interval = code(k, K_I, NULL, NULL);
    return binder_code(k, op, key, interval, body);
}

Judgement path_type(Kernel *k, Scope *s, Term *t)
{
    Judgement f;
    Value *fn, *type;
    Code *path;
    if (t->form == SIMPLE_PATH) {
        f = formation(k, s, t->as.path.family);
        f.code = abstract_i(k, K_FUN, ++k->fresh, f.code);
    } else {
        f = family(k, s, t->as.path.family);
    }
    fn = eval(k, f.code, environment(s));
    path = code(k, K_PATH, f.code, NULL);
    type = apply(k, fn, &k->zero);
    path->b = check(k, s, t->as.path.left, type);
    type = apply(k, fn, &k->one);
    path->c = check(k, s, t->as.path.right, type);
    return (Judgement){path, f.type};
}

static void second_endpoint(Kernel *k, Position at, Value *right, Value *expected)
{
    if (!equal(k, right, expected->c))
        fault(k, at, "PATH_BOUNDARY", "wrong path value at 1",
              "check the second endpoint");
}

Judgement reflection(Kernel *k, Term *t, Value *expected)
{
    Value *generic, *start;
    Code *body;
    if (!expected || expected->op != K_PATH)
        fault(k, t->at, "REFL_EXPECT", "refl needs an expected path",
              "give a path type with a constant family");
    generic = apply(k, expected->a, fresh(k, &k->interval));
    start = apply(k, expected->a, &k->zero);
    if (!equal(k, generic, start))
        fault(k, t->at, "REFL_EXPECT", "refl needs a constant family",
              "give a line in the stated family");
    second_endpoint(k, t->at, expected->b, expected);
    body = quote(k, expected->b);
    return (Judgement){abstract_i(k, K_LINE, ++k->fresh, body), expected};
}

Judgement line_term(Kernel *k, Scope *s, Term *t, Value *expected)
{
    Env *env = environment(s);
    Judgement domain = formation(k, s, t->as.binder.domain);
    Value *type = eval(k, domain.code, env);
    Scope *local;
    Code *body, *line;
    Value *fn, *left, *right, *inferred = NULL;
    require_type(k, t->as.binder.domain->at, type, &k->interval);
    local = bind_local(k, s, t->as.binder.name, domain.code, type, NULL);
    if (expected && expected->op == K_PATH) {
        Value *fibre = apply(k, expected->a, local->env->value);
        body = check(k, local, t->as.binder.body, fibre);
    } else {
        Judgement j = infer(k, local, t->as.binder.body);
        Code *range = quote(k, j.type);
        Code *f = abstract_i(k, K_FUN, local->env->key, range);
        inferred = eval(k, f, env);
        body = j.code;
    }
    line = abstract_i(k, K_LINE, local->env->key, body);
    fn = eval(k, line, env);
    left = project(k, fn, &k->zero);
    /* Do not spend the rest of the budget on a second endpoint when
       the first one is already wrong. */
    if (!inferred && !equal(k, left, expected->b))
        fault(k, t->at, "PATH_BOUNDARY", "wrong path value at 0",
              "check the first endpoint");
    right = project(k, fn, &k->one);
    if (inferred)
        expected = path_value(k, inferred, left, right);
    else
        second_endpoint(k, t->at, right, expected);
    return (Judgement){line, expected};
}

Judgement projection(Kernel *k, Scope *s, Term *t)
{
    Judgement p = infer(k, s, t->as.use.path);
    Code *index;
    Value *fibre;
    if (p.type->op != K_PATH)
        fault(k, t->as.use.path->at, "PATH_EXPECT", "expected a path",
              "use at with a Path or PathP value");
    index = check(k, s, t->as.use.index, &k->interval);
    fibre = apply(k, p.type->a, eval(k, index, environment(s)));
    return (Judgement){code(k, K_AT, p.code, index), fibre};
}

static void no_transport(Kernel *k, Position at)
{
    fault(k, at, "TRANSPORT_FILL", "cannot fill this transport",
          "use equal indices or a supported family");
}

/* For F t = Path I (L t) (R t), try the square
   B t j = L t join (u j join (j meet R t)).
   The square is code in the core. Check its three given sides before
   using the fourth. No operation on an opaque family is assumed. */
static Code *square(Kernel *k, Env *env, Position at, Value *t, Value *fibre,
                    Code *u)
{
    Value *j = fresh(k, &k->interval);
    Code *index, *left, *right, *body, *fill;
    Value *fn, *source, *given, *line;
    if (fibre->op != K_PATH || apply(k, fibre->a, j)->op != K_I)
        no_transport(k, at);
    index = reference(k, j->key);
    left = quote(k, fibre->b);
    right = quote(k, fibre->c);
    body = code(k, K_JOIN, code(k, K_AT, u, index), code(k, K_MEET, index, right));
    body = code(k, K_JOIN, left, body);
    fill = abstract_i(k, K_FUN, t->key, abstract_i(k, K_LINE, j->key, body));
    fn = eval(k, fill, env);
    source = apply(k, fn, &k->zero);
    given = eval(k, u, env);
    line = apply(k, fn, t);
    if (!equal(k, source, given) ||
        !equal(k, project(k, line, &k->zero), fibre->b) ||
        !equal(k, project(k, line, &k->one), fibre->c))
        no_transport(k, at);
    return fill;
}

Judgement transport(Kernel *k, Scope *s, Term *t)
{
    Env *env = environment(s);
    Judgement f = family(k, s, t->as.move.family);
    Value *fn = eval(k, f.code, env);
    Code *from = check(k, s, t->as.move.from, &k->interval);
    Code *to = check(k, s, t->as.move.to, &k->interval);
    Value *r = eval(k, from, env);
    Value *end = eval(k, to, env);
    Value *source = apply(k, fn, r);
    Code *u = check(k, s, t->as.move.value, source);
    Value *target = apply(k, fn, end);
    if (!equal(k, r, end)) {
        Value *i = fresh(k, &k->interval);
        Value *fibre = apply(k, fn, i);
        if (!equal(k, fibre, source)) {
            Code *fill;
            if (r->op != K_ZERO)
                no_transport(k, t->at);
            fill = square(k, env, t->at, i, fibre, u);
            u = code(k, K_APP, fill, to);
        }
    }
    return (Judgement){u, target};
}
