/* Portable checked code. Save the two closed code roots, finite
   constants and shared subgraphs. Never write a pointer or a C struct.
   Link operands are occurrence numbers, not the old global values. */
#include "store.h"
#include "finite.h"

#include <stdint.h>
#include <string.h>

enum { OBJECTS = 65536, CHAINS = 8192, PROGRAM_BYTES = 4194304 };

typedef enum { INSTRUCTION, CONSTANT, DESCRIPTION, ALGEBRA, FIELD, SIZE } Tag;
typedef struct {
    void *p;
    Tag tag;
    unsigned next;
} Object;

struct Codec {
    Session *session;
    int reading;
    unsigned used, offset, length, base, span, count;
    Global **links;
    unsigned char *bytes;
    unsigned chain[CHAINS];
    Object graph[OBJECTS + 1];
    unsigned char output[PROGRAM_BYTES];
};

static void bytes(Codec *c, void *buf, unsigned n)
{
    if (n > c->length - c->offset) {
        if (c->reading)
            invalid_store(c->session);
        limit(c->session);
    }
    if (n) {
        if (c->reading)
            memcpy(buf, c->bytes + c->offset, n);
        else
            memcpy(c->bytes + c->offset, buf, n);
        c->offset += n;
    }
}

static unsigned word(Codec *c, unsigned n, unsigned max)
{
    unsigned char b[4];
    if (!c->reading) {
        b[0] = n;
        b[1] = n >> 8;
        b[2] = n >> 16;
        b[3] = n >> 24;
    }
    bytes(c, b, 4);
    n = b[0] | ((unsigned)b[1] << 8) | ((unsigned)b[2] << 16) | ((unsigned)b[3] << 24);
    if (n > max)
        invalid_store(c->session);
    return n;
}

static Text string(Codec *c, Text t, unsigned max)
{
    unsigned n = word(c, (unsigned)t.len, max);
    char *data = c->reading ? reserve(c->session, n + 1) : (char *)t.data;
    bytes(c, data, n);
    return (Text){data, n};
}

static unsigned char *array(Codec *c, unsigned char *p, unsigned n)
{
    if (!word(c, p != NULL, 1))
        return NULL;
    if (c->reading)
        p = reserve(c->session, n);
    bytes(c, p, n);
    return p;
}

/* Number objects on first encounter. A reference to an existing
   number must have the same sort, including the trace size back edge. */
static void *object(Codec *c, Tag tag, void *p)
{
    static const size_t sizes[] = {
        sizeof(Code), sizeof(Value), sizeof(Schema), sizeof(Monoid), sizeof(Column), sizeof(Count)
    };
    unsigned id = 0;
    if (c->reading) {
        id = word(c, 0, OBJECTS);
        if (!id)
            return NULL;
        if (id > c->used + 1)
            invalid_store(c->session);
        if (id > c->used) {
            ++c->used;
            c->graph[id].p = reserve(c->session, sizes[tag]);
            c->graph[id].tag = tag;
        }
        if (c->graph[id].tag != tag)
            invalid_store(c->session);
        return c->graph[id].p;
    }
    if (p) {
        unsigned bucket = ((uintptr_t)p >> 3) % CHAINS;
        for (id = c->chain[bucket]; id; id = c->graph[id].next) {
            search_step(c->session);
            if (c->graph[id].p == p && c->graph[id].tag == tag)
                break;
        }
        if (!id) {
            if (c->used == OBJECTS)
                limit(c->session);
            id = ++c->used;
            c->graph[id] = (Object){p, tag, c->chain[bucket]};
            c->chain[bucket] = id;
        }
    }
    word(c, id, OBJECTS);
    return p;
}

static void instruction(Codec *c, Code *e)
{
    unsigned key;
    e->op = word(c, e->op, K_FINITE);
    switch (e->op) {
    case K_VAR: case K_PI: case K_FUN: case K_LINE: case K_LET:
        key = word(c, c->reading ? 0 : e->key - c->base, c->span);
        if (!key)
            invalid_store(c->session);
        e->key = c->base + key;
        break;
    case K_TYPE:
        e->key = word(c, e->key, 65536);
        break;
    case K_FINITE:
        e->key = word(c, e->key, F_IS_SOME);
        break;
    case K_GLOBAL:
        e->key = word(c, e->key, c->count);
        if (e->key)
            e->global = c->links[e->key - 1]->value;
        else
            e->global = object(c, CONSTANT, e->global);
        if (!e->global)
            invalid_store(c->session);
        return;
    case K_LITERAL:
        invalid_store(c->session);
        return;
    default:
        break;
    }
    e->a = object(c, INSTRUCTION, e->a);
    e->b = object(c, INSTRUCTION, e->b);
    e->c = object(c, INSTRUCTION, e->c);
}

static void constant_value(Codec *c, Value *v)
{
    Literal *a;
    v->op = word(c, v->op, K_FINITE);
    if (v->op == K_FINITE) {
        v->key = word(c, v->key, F_IS_SOME);
        v->a = object(c, CONSTANT, v->a);
        v->b = object(c, CONSTANT, v->b);
        v->c = object(c, CONSTANT, v->c);
        return;
    }
    if (v->op != K_LITERAL)
        invalid_store(c->session);
    if (c->reading)
        v->literal = reserve(c->session, sizeof(Literal));
    a = v->literal;
    v->key = word(c, v->key, L_LABEL);
    switch (v->key) {
    case L_PRESENTATION: a->schema = object(c, DESCRIPTION, a->schema); break;
    case L_MONOID: a->monoid = object(c, ALGEBRA, a->monoid); break;
    case L_NUMBER: a->number = object(c, SIZE, a->number); break;
    case L_COLUMN: a->column = object(c, FIELD, a->column); break;
    case L_LABEL:
        if (c->reading)
            a->label = reserve(c->session, sizeof(Text));
        *a->label = string(c, *a->label, MAX_NAME);
        break;
    case L_SUMMARY:
        if (c->reading)
            a->summary = reserve(c->session, sizeof(Summary));
        bytes(c, &a->summary->starts, 1);
        bytes(c, &a->summary->finishes, 1);
        bytes(c, a->summary->seen, TRACE_BOUND);
        break;
    }
}

static void finite_description(Codec *c, Schema *p)
{
    unsigned n = 0, m = 0;
    p->shape = word(c, p->shape, BUILDS);
    p->bound = word(c, p->bound, CAPACITY_BOUND);
    p->a = object(c, DESCRIPTION, p->a);
    p->b = object(c, DESCRIPTION, p->b);
    p->count = object(c, SIZE, p->count);
    p->monoid = object(c, ALGEBRA, p->monoid);
    p->fields = object(c, FIELD, p->fields);
    if (!c->reading) {
        if (p->labels) {
            size_t i;
            Text digits = p->count->digits;
            for (i = 0; i < digits.len; ++i)
                n = 10 * n + digits.data[i] - '0';
        }
        if (p->representative)
            m = p->monoid->size;
    }
    n = word(c, n, ALPHABET_BOUND);
    m = word(c, m, TABLE_BOUND * TABLE_BOUND);
    p->labels = array(c, p->labels, n);
    p->representative = array(c, p->representative, m);
    bytes(c, p->inputs, TRACE_BOUND);
    /* order and order_size cache trace search. Recompute on demand. */
}

static void finite_monoid(Codec *c, Monoid *m)
{
    m->size = word(c, m->size, TABLE_BOUND * TABLE_BOUND);
    m->unit = word(c, m->unit, TABLE_BOUND * TABLE_BOUND);
    m->depth = word(c, m->depth, QUERY_BOUND);
    m->base = object(c, ALGEBRA, m->base);
    m->compact = object(c, DESCRIPTION, m->compact);
    m->table = array(c, m->table, m->size * m->size);
}

static void finite_column(Codec *c, Column *p)
{
    p->name = string(c, p->name, MAX_NAME);
    p->domain = object(c, DESCRIPTION, p->domain);
    p->range = object(c, DESCRIPTION, p->range);
    p->width = word(c, p->width, ALPHABET_BOUND);
    p->length = word(c, p->length, ALPHABET_BOUND * TABLE_BOUND * TABLE_BOUND);
    p->output = array(c, p->output, p->length);
    p->next = array(c, p->next, p->length);
    p->rest = object(c, FIELD, p->rest);
}

static void finite_size(Codec *c, Count *p)
{
    p->form = word(c, p->form, LOC_SIZE);
    p->digits = string(c, p->digits, DIGIT_BOUND);
    p->a = object(c, SIZE, p->a);
    p->b = object(c, SIZE, p->b);
    p->trace = object(c, DESCRIPTION, p->trace);
}

static Codec *start(Session *s, Global **links, unsigned count, unsigned base)
{
    Codec *c = s->codec;
    if (!c)
        c = s->codec = reserve(s, sizeof(*c));
    c->session = s;
    c->used = c->offset = 0;
    c->links = links;
    c->count = count;
    c->base = base;
    return c;
}

static void program(Codec *c, Global *g)
{
    unsigned i;
    if (!word(c, 1, 1))
        invalid_store(c->session);
    c->span = word(c, c->span, ITEM_FUEL);
    g->annotation = object(c, INSTRUCTION, g->annotation);
    g->body = object(c, INSTRUCTION, g->body);
    for (i = 1; i <= c->used; ++i) {
        Object *o = &c->graph[i];
        switch (o->tag) {
        case INSTRUCTION: instruction(c, o->p); break;
        case CONSTANT: constant_value(c, o->p); break;
        case DESCRIPTION: finite_description(c, o->p); break;
        case ALGEBRA: finite_monoid(c, o->p); break;
        case FIELD: finite_column(c, o->p); break;
        case SIZE: finite_size(c, o->p); break;
        }
    }
    if (!g->body || (c->reading && c->offset != c->length))
        invalid_store(c->session);
}

void encode_program(Session *s, Version *v, unsigned base, Global **links, unsigned count)
{
    Codec *c = start(s, links, count, base);
    c->reading = 0;
    c->length = PROGRAM_BYTES;
    c->bytes = c->output;
    c->span = s->kernel->fresh - base;
    memset(c->chain, 0, sizeof(c->chain));
    program(c, v->checked);
    v->program = reserve(s, c->offset);
    memcpy(v->program, c->output, c->offset);
    v->length = c->offset;
}

/* Restore code, then evaluate with the actual dependencies. The
   evaluator still charges the item budget. There is no type check here. */
void restore_program(Session *s, Version *v, Global **links, unsigned count)
{
    Kernel *k = s->kernel;
    Codec *c = start(s, links, count, k->fresh);
    Global *g = reserve(s, sizeof(*g));
    c->reading = 1;
    c->length = v->length;
    c->bytes = v->program;
    program(c, g);
    if (!g->annotation && v->kind != TEST)
        invalid_store(s);
    k->fresh += c->span;
    k->file = s->file;
    k->start = s->at;
    k->fuel = ITEM_FUEL;
    k->depth = 0;
    if (setjmp(k->stop))
        failed_file(s);
    g->type = g->annotation ? eval(k, g->annotation, NULL)
                            : quotient(k, make_schema(k, LOGICAL, NULL, NULL, 0));
    g->value = eval(k, g->body, NULL);
    v->checked = g;
}
