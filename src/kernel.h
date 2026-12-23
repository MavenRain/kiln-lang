#ifndef KILN_KERNEL_H
#define KILN_KERNEL_H

#include "syntax.h"

#include <setjmp.h>

/* The evaluator sees checked code only. Binding keys are fresh in the
   file. A closed global can be shared without a second name lookup. */
typedef enum {
    K_TYPE, K_I, K_ZERO, K_ONE, K_VAR, K_PI, K_FUN, K_PATH, K_LINE,
    K_APP, K_AT, K_MEET, K_JOIN, K_GLOBAL, K_LET, K_LITERAL, K_FINITE
} Op;

typedef struct Code Code;
typedef struct Value Value;
typedef struct Env Env;
typedef struct Scope Scope;
typedef struct Global Global;
typedef struct Tube Tube;
typedef union Literal Literal;
typedef struct FiniteBlock FiniteBlock;

struct Code {
    Op op;
    unsigned key;
    Code *a, *b, *c;
    Value *global;
};

/* For a binder, a is the domain and body and env form the closure.
   For a path type, a is the family, b and c are the ends. Neutrals
   carry a type so that even a variable path computes at either end. */
struct Value {
    Op op;
    unsigned key;
    Value *a, *b, *c;
    Value *type;
    Code *body;
    Env *env;
    Literal *literal;
};

struct Env {
    Env *outer;
    unsigned key;
    Value *value;
};

/* Keep the code of local types and definitions. When a face fixes an
   earlier variable, later bindings must use their restricted types. */
struct Scope {
    Scope *outer;
    Text name;
    Code *domain, *definition;
    Value *type;
    Env *env;
};

struct Global {
    Global *next;
    Text name;
    Value *type, *value;
    Code *annotation, *body;
};

struct Tube {
    Tube *next;
    Position at;
    Value *dimension, *end;
    Code *body;
};

typedef union {
    Code code;
    Value value;
    Env env;
    Scope scope;
    Global global;
    Tube tube;
} Cell;

enum {
    ITEM_FUEL = 65536,
    CHECK_DEPTH = 384,
    FILE_CELLS = 524288,
    BUCKETS = 4096
};

typedef struct {
    File *file;
    Position start, action_at;
    unsigned fuel, depth, used, fresh;
    Value interval, zero, one;
    FiniteBlock *blocks;
    struct DecodedGraph *decoded;
    size_t finite_bytes;
    Global *names[BUCKETS];
    Global **links;
    int inspected, independent;
    jmp_buf stop;
    Cell cells[FILE_CELLS];
} Kernel;

typedef struct {
    Code *code;
    Value *type;
} Judgement;

void fault(Kernel *k, Position at, const char *code,
           const char *message, const char *hint);
Kernel *kernel_new(File *file);
void kernel_free(Kernel *k);
Global *check_resolved(Kernel *k, File *file, Item *item, Global **links);
void spend(Kernel *k);
void exhausted(Kernel *k);
void enter(Kernel *k);
void leave(Kernel *k);
Cell *cell(Kernel *k);

Code *code(Kernel *k, Op op, Code *a, Code *b);
Code *binder_code(Kernel *k, Op op, unsigned key, Code *domain, Code *body);
Code *reference(Kernel *k, unsigned key);
Value *universe_value(Kernel *k, unsigned level);
Value *neutral(Kernel *k, unsigned key, Value *type);
Value *fresh(Kernel *k, Value *type);
Value *path_value(Kernel *k, Value *family, Value *left, Value *right);
Env *extend(Kernel *k, Env *env, unsigned key, Value *value);
Env *environment(Scope *scope);
Value *eval(Kernel *k, Code *e, Env *env);
Value *apply(Kernel *k, Value *fn, Value *arg);
Value *project(Kernel *k, Value *path, Value *index);
Code *quote(Kernel *k, Value *v);
int equal(Kernel *k, Value *a, Value *b);

Judgement infer(Kernel *k, Scope *s, Term *t);
Code *check(Kernel *k, Scope *s, Term *t, Value *expected);
Judgement formation(Kernel *k, Scope *s, Term *t);
Judgement lookup(Kernel *k, Scope *s, Token name);
Judgement declared(Kernel *k, Scope *s, Token name);
Scope *bind_local(Kernel *k, Scope *s, Text name, Code *domain,
                  Value *type, Code *definition);
void require_type(Kernel *k, Position at, Value *actual, Value *expected);
Value *end_value(Kernel *k, Token token);

Judgement path_type(Kernel *k, Scope *s, Term *t);
Judgement line_term(Kernel *k, Scope *s, Term *t, Value *expected);
Judgement reflection(Kernel *k, Term *t, Value *expected);
Judgement projection(Kernel *k, Scope *s, Term *t);
Judgement transport(Kernel *k, Scope *s, Term *t);
Judgement composition(Kernel *k, Scope *s, Term *t);

/* Closed finite codes and images share storage. Open finite operations
   have ordinary code operands, including during readback on faces. */
int finite_name(Text name);
Judgement finite_term(Kernel *k, Scope *s, Term *t, Value *expected);
Judgement finite_number(Kernel *k, Token token, Value *expected);
Code *constant(Kernel *k, Value *v);
Value *reduce_finite(Kernel *k, unsigned op, Value *a, Value *b, Value *c);
int finite_equal(Kernel *k, Value *a, Value *b);
void release_finite(Kernel *k);

#endif
