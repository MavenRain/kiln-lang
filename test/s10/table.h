/* Expected plan table bytes for the S10 tests. This encoder follows the
   table definition in docs/NATIVE.md, section 4. It is separate from the
   emitter and from the decoder. Do not share code with them. */
#ifndef KILN_TEST_TABLE_H
#define KILN_TEST_TABLE_H

/* word is the place of the count, item the place of the last element and
   end the place after it. */
typedef struct { size_t word, item, end; } WantList;

typedef struct {
    size_t count;
    unsigned texts, lists;
    size_t text[512];
    WantList list[64];
    unsigned char bytes[65536];
} PlanTable;

static void want_int(PlanTable *t, unsigned long value)
{
    unsigned i;
    for (i = 0; i < 4; ++i) {
        t->bytes[t->count++] = (unsigned char)(value % 256);
        value /= 256;
    }
}

static void want_text(PlanTable *t, const char *text)
{
    size_t n = strlen(text);
    t->text[t->texts++] = t->count;
    want_int(t, n);
    memcpy(t->bytes + t->count, text, n);
    t->count += n;
}

static void want_place(PlanTable *t, const Location *loc)
{
    want_text(t, loc->path);
    want_int(t, loc->source);
}

static void want_list(PlanTable *t, size_t word, size_t item)
{
    WantList *list = &t->list[t->lists++];
    list->word = word;
    list->item = item;
    list->end = t->count;
}

static void want_rule(PlanTable *t, const BuildRule *r)
{
    const BuildCmd *c = &r->cmd;
    size_t word, item;
    unsigned i;
    want_text(t, c->tool.path);
    want_text(t, c->tool.digest.hex);
    want_int(t, c->tool.deterministic);
    want_place(t, &c->cwd);
    want_int(t, c->seconds);
    want_int(t, c->stdout_cap);
    want_int(t, c->stderr_cap);
    word = t->count;
    want_int(t, c->envc);
    for (item = t->count, i = 0; i < c->envc; ++i) {
        item = t->count;
        want_text(t, c->env[i].name);
        want_text(t, c->env[i].value);
    }
    want_list(t, word, item);
    word = t->count;
    want_int(t, c->argc);
    for (item = t->count, i = 0; i < c->argc; ++i) {
        item = t->count;
        want_int(t, c->args[i].kind);
        want_place(t, &c->args[i].loc);
    }
    want_list(t, word, item);
    word = t->count;
    want_int(t, r->count);
    for (item = t->count, i = 0; i < r->count; ++i) {
        item = t->count;
        want_place(t, &r->outputs[i]);
    }
    want_list(t, word, item);
}

static void want_plan(PlanTable *t, const PlanRequest *p)
{
    const BuildGraph *g = &p->graph;
    size_t word, item;
    unsigned i;
    memset(t, 0, sizeof(*t));
    memcpy(t->bytes, "KILNPLAN", 8);
    t->count = 8;
    want_int(t, 1);
    want_text(t, p->target);
    word = t->count;
    want_int(t, g->count);
    want_int(t, g->capacity);
    want_int(t, g->workers);
    want_int(t, g->worker_cap);
    for (item = t->count, i = 0; i < g->count; ++i) {
        item = t->count;
        want_text(t, p->name[i]);
        want_rule(t, &g->rule[i]);
    }
    want_list(t, word, item);
}

#endif
