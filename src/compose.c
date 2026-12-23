#include "kernel.h"

static Value *dimension(Kernel *k, Scope *s, Token token)
{
    Judgement j;
    Value *v;
    if (token.kind == NUMBER)
        return end_value(k, token);
    j = lookup(k, s, token);
    v = eval(k, j.code, environment(s));
    if (j.type->op != K_I || (v->op != K_VAR && v->op != K_ZERO && v->op != K_ONE))
        fault(k, token.at, "FACE_DIM", "invalid face dimension",
              "use a bound interval variable or an end");
    return v;
}

static int fixes(Tube *tube, unsigned key)
{
    return tube && tube->dimension->op == K_VAR && tube->dimension->key == key;
}

/* Substitution must also reach the types of neutrals. In particular,
   a later p : Path I 0 i has endpoint 1 on the face i = 1. */
static Env *restrict_env(Kernel *k, Scope *s, Tube *a, Tube *b)
{
    Env *env;
    Value *v;
    unsigned key;
    if (!s)
        return NULL;
    enter(k);
    env = restrict_env(k, s->outer, a, b);
    key = s->env->key;
    if (fixes(a, key))
        v = a->end;
    else if (fixes(b, key))
        v = b->end;
    else if (s->definition)
        v = eval(k, s->definition, env);
    else
        v = neutral(k, key, eval(k, s->domain, env));
    env = extend(k, env, key, v);
    leave(k);
    return env;
}

static Value *on_tube(Kernel *k, Tube *tube, Env *env, Value *index)
{
    Value *fn = eval(k, tube->body, env);
    return apply(k, fn, index);
}

/* Check each intersection once, on the whole common line. Only
   opposite ends of the same variable make an empty intersection. */
static void intersections(Kernel *k, Scope *s, Tube *earlier, Tube *tube)
{
    Tube *p;
    for (p = earlier; p; p = p->next) {
        Env *env;
        Value *t, *a, *b;
        spend(k);
        if (tube->dimension->op == K_VAR && fixes(p, tube->dimension->key) &&
            p->end != tube->end)
            continue;
        env = restrict_env(k, s, p, tube);
        t = fresh(k, &k->interval);
        a = on_tube(k, p, env, t);
        b = on_tube(k, tube, env, t);
        if (!equal(k, a, b))
            fault(k, tube->at, "FACE_OVERLAP", "tubes disagree on an intersection",
                  "check both tubes on the shared face");
    }
}

static void no_extension(Kernel *k, Position at)
{
    fault(k, at, "HCOMP_FILL", "cannot extend these faces",
          "use a supported type and compatible total tubes");
}

/* A restricted value can move back to the ambient context only when
   each free variable still has its type. Check dependencies in the
   type first. Fresh readback binders do not occur in the outer scope. */
static void check_lift(Kernel *k, Scope *s, Env *face, Code *e, Position at)
{
    enter(k);
    if (e->op == K_VAR) {
        for (; s; s = s->outer, face = face->outer) {
            Value *type;
            spend(k);
            if (s->env->key != e->key)
                continue;
            type = face->value->type;
            if (!type)
                no_extension(k, at);
            if (type != s->type) {
                check_lift(k, s->outer, face->outer, quote(k, type), at);
                if (!equal(k, type, s->type))
                    no_extension(k, at);
            }
            break;
        }
    } else {
        if (e->a)
            check_lift(k, s, face, e->a, at);
        if (e->b)
            check_lift(k, s, face, e->b, at);
        if (e->c)
            check_lift(k, s, face, e->c, at);
    }
    leave(k);
}

static Code *face_body(Kernel *k, Scope *s, Position at, Tube *p, Value *t)
{
    Env *face = restrict_env(k, s, p, NULL);
    Code *body = quote(k, on_tube(k, p, face, t));
    check_lift(k, s, face, body, at);
    return body;
}

/* A lower face contributes its restricted value without an inverse
   dimension. Check the base and all faces before returning the top. */
static Code *extension(Kernel *k, Scope *s, Position at, Code *base, Tube *tubes)
{
    Env *env = environment(s);
    Value *t = fresh(k, &k->interval);
    Code *positive = base, *body;
    Code *fill;
    Value *start, *bottom;
    Tube *p;
    for (p = tubes; p; p = p->next) {
        Code *side;
        spend(k);
        if (p->end != &k->one)
            continue;
        side = face_body(k, s, at, p, t);
        side = code(k, K_MEET, quote(k, p->dimension), side);
        positive = code(k, K_JOIN, positive, side);
    }
    body = positive;
    for (p = tubes; p; p = p->next) {
        Tube opposite;
        Env *off;
        Code *side;
        Value *without, *with;
        spend(k);
        if (p->end != &k->zero)
            continue;
        /* A lower face has no inverse guard. When it disappears its
           contribution must be absorbed by the base and upper faces
           alone. Other lower faces might disappear at the same time. */
        opposite = *p;
        opposite.end = &k->one;
        off = restrict_env(k, s, &opposite, NULL);
        off = extend(k, off, t->key, t);
        side = face_body(k, s, at, p, t);
        without = eval(k, positive, off);
        with = eval(k, code(k, K_JOIN, positive, side), off);
        if (!equal(k, without, with))
            no_extension(k, at);
        body = code(k, K_JOIN, body, side);
    }
    fill = binder_code(k, K_FUN, t->key, quote(k, &k->interval), body);
    start = apply(k, eval(k, fill, env), &k->zero);
    bottom = eval(k, base, env);
    if (!equal(k, start, bottom))
        no_extension(k, at);
    for (p = tubes; p; p = p->next) {
        Env *face = restrict_env(k, s, p, NULL);
        Value *actual = apply(k, eval(k, fill, face), t);
        Value *side = on_tube(k, p, face, t);
        spend(k);
        if (!equal(k, actual, side))
            no_extension(k, at);
    }
    return code(k, K_APP, fill, quote(k, &k->one));
}

Judgement composition(Kernel *k, Scope *s, Term *t)
{
    Env *env = environment(s);
    Judgement annotation = formation(k, s, t->as.box.type);
    Value *type = eval(k, annotation.code, env);
    Code *base = check(k, s, t->as.box.base, type);
    Code *domain = quote(k, &k->interval);
    Code *pi = binder_code(k, K_PI, ++k->fresh, domain, annotation.code);
    Value *tube_type = eval(k, pi, env);
    Tube *tubes = NULL, **tail = &tubes, *full = NULL;
    Face *f;
    int stationary = 1;
    Code *result = base;
    for (f = t->as.box.faces; f; f = f->next) {
        Tube *p = &cell(k)->tube;
        Env *face;
        Value *bottom, *start, *generic;
        spend(k);
        p->at = f->dimension.at;
        p->dimension = dimension(k, s, f->dimension);
        p->end = end_value(k, f->end);
        p->body = check(k, s, f->tube, tube_type);
        if (p->dimension->op != K_VAR) {
            if (p->dimension != p->end)
                continue;
            full = p;
        }
        face = restrict_env(k, s, p, NULL);
        bottom = eval(k, base, face);
        start = on_tube(k, p, face, &k->zero);
        if (!equal(k, start, bottom))
            fault(k, p->at, "FACE_BASE", "tube does not start at the base",
                  "check the tube at 0 on this face");
        intersections(k, s, tubes, p);
        generic = on_tube(k, p, face, fresh(k, &k->interval));
        if (!equal(k, generic, bottom))
            stationary = 0;
        *tail = p;
        tail = &p->next;
    }
    if (full) {
        result = code(k, K_APP, full->body, quote(k, &k->one));
    } else if (!stationary) {
        if (type->op != K_I)
            no_extension(k, t->at);
        result = extension(k, s, t->at, base, tubes);
    }
    return (Judgement){result, type};
}
