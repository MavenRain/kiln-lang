/* Form the expected statement from the host's openings. The verifier
   does not link this file. None of these assignments is an AIR check. */
#include "air_internal.h"
#include "runtime.h"
#include <string.h>

/* Largest input is 4+32+8*65 bytes. */
typedef struct { unsigned char bytes[556]; unsigned n; } Message;

static void begin(Message *a, const char *tag)
{
    a->n = 4;
    memcpy(a->bytes, tag, 4);
}

static void push(Message *a, ZkDigest h)
{
    memcpy(a->bytes+a->n, h.bytes, 32);
    a->n += 32;
}

static void number(Message *a, unsigned n)
{
    zk_word(a->bytes+a->n, n);
    a->n += 4;
}

static ZkDigest close_message(const Message *a)
{
    return zk_raw_hash(a->bytes, (ZkLength){a->n});
}

static ZkDigest source_tree(const ZkDigest *files, unsigned n, ZkDigest salt)
{
    ZkDigest zero = {{0}}, tree[AIR_SOURCES_MAX];
    Message a;
    unsigned count = 1, i;
    while (count < n)
        count *= 2;
    for (i = 0; i < count; ++i) {
        begin(&a, "K9SL");
        number(&a, i);
        push(&a, i < n ? files[i] : zero);
        tree[i] = close_message(&a);
    }
    while (count > 1) {
        count /= 2;
        for (i = 0; i < count; ++i) {
            begin(&a, "K9SN");
            push(&a, tree[2*i]);
            push(&a, tree[2*i+1]);
            tree[i] = close_message(&a);
        }
    }
    begin(&a, "K9SR");
    push(&a, salt);
    number(&a, n);
    push(&a, n ? tree[0] : zero);
    return close_message(&a);
}

static ZkDigest binding(ZkDigest key, const ZkDigest *files, unsigned count)
{
    unsigned i;
    Message a;
    begin(&a, "K9OB");
    push(&a, key);
    number(&a, count);
    for (i = 0; i < count; ++i)
        push(&a, files[i]);
    return close_message(&a);
}

void air_binding(const ZkDigest *key, const ZkDigest *files, unsigned count, ZkDigest *out)
{
    *out = binding(*key, files, count);
}

void air_link_tag(const ZkDigest *blinder, const ZkDigest *binding, ZkDigest *tag)
{
    Message a;
    begin(&a, "K12T");
    push(&a, *blinder);
    push(&a, *binding);
    *tag = close_message(&a);
}

AirError air_commit(const AirWitness *w, const AirOptions *o,
                    AirStatement *out, AirReceipt *receipt)
{
    AirStatement s = {0};
    AirReceipt r = {0};
    AirFiles index;
    AirShape shape;
    Message a;
    AirError e;
    ZkDigest plan, files[AIR_FILES];
    unsigned char wire[AIR_PUBLIC_CAP];
    size_t length;
    unsigned i, j;
    if (!w || !o || !out || !receipt)
        return AIR_ARGUMENT;
    s.graph = w->graph;
    s.options = *o;
    e = air_index(&s.graph, &index);
    if (!e)
        e = air_shape(&s, &shape);
    if (!e)
        e = air_plan_hash(&s.graph, &plan);
    if (e)
        return e;
    for (i = 0; i < index.files; ++i) {
        const AirFile *f = &w->file[i];
        if (o->mode == AIR_BYTES) {
            if (f->n > AIR_FILE_MAX)
                return AIR_FILE;
            files[i] = zk_raw_hash(f->bytes, (ZkLength){f->n});
        } else {
            if (f->n != 32)
                return AIR_FILE;
            memcpy(files[i].bytes, f->bytes, 32);
        }
    }
    s.source = source_tree(files, index.sources, w->blind[1]);
    begin(&a, "K9CA");
    push(&a, w->blind[2]);
    for (i = 0; i < AIR_CACHE_SLOTS; ++i) {
        const AirEntry *v = &w->cache[i];
        if (v->valid > 1)
            return AIR_WITNESS;
        a.bytes[a.n++] = v->valid;
        push(&a, v->snapshot);
        push(&a, v->binding);
    }
    s.cache = close_message(&a);
    begin(&a, "K9PL");
    push(&a, w->blind[0]);
    push(&a, plan);
    for (i = 0; i < s.graph.count; ++i) {
        ActionRecord step;
        if (s.graph.key[i] != i)
            continue;
        key_fields(&s.graph.rule[i], &step);
        step.found = o->step[i].found;
        step.available = (1u << step.inputs)-1;
        for (j = 0; j < step.inputs; ++j) {
            int k = air_locate(&s.graph, &index, &step.reads[j].loc);
            if (k < 0)
                return AIR_PLAN;
            air_hex(files[k], &step.reads[j].digest);
        }
        if (!key_finish(&step) || !air_from_hex(&step.key, &r.key[i]) ||
            !air_from_hex(&step.command, &r.command[i]) ||
            !air_from_hex(&step.snapshot, &r.snapshot[i]))
            return AIR_WITNESS;
        push(&a, r.command[i]);
        r.binding[i] = binding(r.key[i], files+index.output[i], step.count);
    }
    s.plan = close_message(&a);
    begin(&a, "K9OU");
    push(&a, w->blind[3]);
    push(&a, s.plan);
    for (i = 0; i < s.graph.count; ++i)
        if (s.graph.key[i] == i)
            push(&a, r.binding[i]);
    s.output = close_message(&a);
    /* Never copy secret C strings or uninitialized host padding out. */
    e = air_encode(&s, wire, sizeof(wire), &length);
    if (!e)
        e = air_decode(wire, length, out);
    if (!e)
        *receipt = r;
    return e;
}
