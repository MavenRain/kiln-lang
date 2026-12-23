#ifndef KILN_FINITE_H
#define KILN_FINITE_H

#include "kernel.h"

enum {
    TABLE_BOUND = 16,
    ALPHABET_BOUND = 64,
    FIELD_BOUND = 16,
    QUERY_BOUND = 16,
    TRACE_BOUND = 8,
    CAPACITY_BOUND = 65535,
    DIGIT_BOUND = 128,
    FINITE_BYTES = 8388608
};

typedef struct Monoid Monoid;
typedef struct Schema Schema;
typedef struct Column Column;
typedef struct Count Count;
typedef struct Summary Summary;

/* A twist uses the product of two carriers. Only a numbered base
   monoid stores a table. A compact monoid uses its signature code
   and leaves size zero to indicate that ranks are unavailable. */
struct Monoid {
    unsigned size, unit, depth;
    unsigned char *table;
    Monoid *base;
    Schema *compact;
};

struct Column {
    Text name;
    Schema *domain, *range;
    unsigned width, length;
    unsigned char *output, *next;
    Column *rest;
};

typedef enum { DECIMAL, PLUS, TIMES, POWER, SERIES, TRACE_SIZE, BUILD_SIZE, LOC_SIZE } CountForm;
struct Count {
    CountForm form;
    Text digits;
    Count *a, *b;
    Schema *trace;
};

/* These are descriptions of signatures and their image maps. Only
   F_QUOT applied to a presentation constructs a data type. */
typedef enum {
    INDEXED, SINGLE, LOGICAL, CARRIER, TAGGED, PRODUCT, OPTIONAL, WORDS,
    MAPPING, CELLS, COCELLS, RULES, TRACES, BUILDS
} Shape;

struct Schema {
    Shape shape;
    unsigned bound;
    Schema *a, *b;
    Count *count;
    Monoid *monoid;
    Column *fields;
    unsigned char *representative;
    unsigned char *labels;
    unsigned char inputs[TRACE_BOUND];
    Summary *order;
    unsigned order_size;
};

struct Summary {
    unsigned char starts, finishes, seen[TRACE_BOUND];
};

typedef enum {
    L_PRESENTATION, L_MONOID, L_NUMBER, L_COLUMN, L_SUMMARY, L_LABEL
} LiteralKind;

union Literal {
    Schema *schema;
    Monoid *monoid;
    Count *number;
    Column *column;
    Summary *summary;
    Text *label;
};

typedef enum {
    F_PRESENTATION, F_MONOID, F_QUOT, F_DESCRIBE, F_MONOID_OF, F_SIZE_CODE,
    F_PAIR, F_FIRST, F_SECOND, F_LEFT, F_RIGHT, F_NONE, F_SOME,
    F_NIL, F_CONS, F_BLANK, F_PUT, F_GET, F_CHOICE, F_BRANCH,
    F_TIMES, F_IMAGE, F_WRAP, F_FOLD, F_STATE, F_ANSWER, F_NEXT,
    F_EMPTY, F_SINGLETON, F_UNION, F_MEMBER,
    F_START, F_FINISH, F_APPEND, F_BEFORE,
    F_ACTIONS, F_DEPS, F_EVENTS, F_RANK_CUT, F_OWNER_CUT, F_ORIGIN_CUT,
    F_RUN_OF, F_GRAPH_OF, F_START_CUT, F_DONE_REST, F_LANE_CUT, F_SITE,
    F_COMMAND_OF, F_READ_VALUES, F_OTHER_WRITES, F_FINISH_STORE, F_WORKER_CUT,
    F_LOC_PRESENTATION, F_LOC_VALUE, F_IS_SOME
} Operation;

/* Finite operations in the prelude have fixed arities. A local or
   global definition of the same name takes precedence. */
typedef enum {
    B_PRESENTATION, B_MONOID, B_DESCRIBE, B_MONOID_OF, B_CARRIER, B_TW, B_ONE, B_TIMES,
    B_ACT, B_CLASSES, B_DIGITS, B_UNIT_TYPE, B_BOOL, B_UNIT, B_FALSE, B_TRUE,
    B_SUM, B_PROD, B_OPTION, B_LIST, B_BYTES, B_WORD, B_MAP,
    B_INL, B_INR, B_PAIR, B_FIRST, B_SECOND, B_NONE, B_SOME, B_NIL, B_CONS,
    B_BLANK, B_PUT, B_GET, B_EMPTY, B_APPEND, B_FOLD, B_UNFOLD,
    B_RULES, B_TRACE, B_MEMBER, B_BEFORE
} Builtin;

typedef struct {
    Scope *scope;
    Position at;
    Value *expected;
    Term *x, *y, *z;
} Call;

/* Space, constructors and typing. */
void *finite_space(Kernel *k, size_t size);
int text_same(Text x, Text y);
int named(Text x, const char *word);
unsigned bounded(Kernel *k, Text digits, unsigned max);
unsigned capacity(Kernel *k, Term *t);
Value *literal(Kernel *k, LiteralKind kind);
int is_literal(Value *v, LiteralKind kind);
int is_op(Value *v, Operation op);
Value *node_value(Kernel *k, Operation op, Value *a, Value *b, Value *c);
Code *operation(Kernel *k, Operation op, Code *a, Code *b, Code *c);
Value *number_value(Kernel *k, unsigned n);
Value *presentation(Kernel *k, Schema *schema);
Value *quotient(Kernel *k, Schema *schema);
Schema *schema_of(Value *type);
int same_schema(Kernel *k, Schema *a, Schema *b);
Schema *need_schema(Kernel *k, Position at, Value *type);
Schema *alphabet(Kernel *k, Scope *s, Term *term);
Schema *make_schema(Kernel *k, Shape shape, Schema *a, Schema *b, unsigned n);
Schema *index_schema(Kernel *k, Count *count);
Judgement as_type(Kernel *k, Schema *schema);
Judgement known(Kernel *k, Value *v, Value *type);
void mismatch(Kernel *k, Position at);
Schema *expect_shape(Kernel *k, Call *call, Shape shape);

/* Cardinal expressions. */
Count *natural(Kernel *k, unsigned n);
Count *decimal_count(Kernel *k, Position at, Text digits);
Count *formula(Kernel *k, CountForm form, Count *a, Count *b);
int count_equal(Kernel *k, Count *a, Count *b);
int decimal_less(Text x, Text y);
Count *to_digits(Kernel *k, Position at, Count *count);

/* Signatures, monoids and tabulated observations. */
Value *monoid_value(Kernel *k, Monoid *m);
Monoid *image_monoid(Kernel *k, Schema *schema);
Value *monoid_unit(Kernel *k, Monoid *m);
Monoid *concrete_monoid(Kernel *k, Scope *s, Term *t);
Judgement read_monoid(Kernel *k, Term *t);
Judgement context_call(Kernel *k, Builtin fn, Call *call);
unsigned multiply_rank(Kernel *k, Monoid *m, unsigned x, unsigned y);
Code *product_code(Kernel *k, Monoid *m, Code *x, Code *y);
Value *multiply(Kernel *k, Value *m, Value *x, Value *y);
int same_monoid(Kernel *k, Monoid *m, Monoid *n);
int same_fields(Kernel *k, Column *p, Column *q);
Schema *carrier(Kernel *k, Monoid *m);
Judgement table_term(Kernel *k, Scope *s, Term *t);
Judgement table_call(Kernel *k, Builtin fn, Call *call);
Judgement cell_push(Kernel *k, Schema *schema, Scope *s, Term *t, Judgement h);
Code *cell_append(Kernel *k, Schema *schema, Code *left, Code *right);
Value *table_reduce(Kernel *k, Operation op, Value *a, Value *b, Value *c);

/* Compact signatures and rank on finite table alphabets. */
unsigned width(Kernel *k, Schema *p);
int rank_value(Kernel *k, Schema *p, Value *v);
Value *unrank(Kernel *k, Schema *p, unsigned index);
Judgement data_call(Kernel *k, Builtin fn, Call *call);
Judgement selection(Kernel *k, Scope *s, Term *t, Value *expected);
Value *data_reduce(Kernel *k, Operation op, Value *a, Value *b, Value *c);
int map_equal(Kernel *k, Value *a, Value *b);

/* The two history monoids. */
Judgement history_call(Kernel *k, Builtin fn, Call *call);
Judgement history_push(Kernel *k, Scope *s, Term *t);
Value *history_unit(Kernel *k, Schema *p);
Value *history_reduce(Kernel *k, Operation op, Value *a, Value *b, Value *c);
int set_equal(Kernel *k, Value *a, Value *b);
unsigned trace_size(Kernel *k, Schema *p);
unsigned history_width(Kernel *k, Schema *p);
int history_rank(Kernel *k, Schema *p, Value *v);
Value *history_unrank(Kernel *k, Schema *p, unsigned rank);

/* Compact labels for the build prelude. */
int build_name(Text name);
unsigned build_width(Schema *p);
int build_item_type(Kind kind, Schema *p);
void capture_target(Kernel *k, Item *item, Global *g);
Judgement build_term(Kernel *k, Scope *s, Term *t, Value *expected);
Value *build_reduce(Kernel *k, Operation op, Value *a, Value *b, Value *c);

#endif
