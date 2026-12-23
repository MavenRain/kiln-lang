/* Exercise the witness, identities and lookup independently of FRI. */
#include "air_case.h"

static AirWitness w;
static AirOptions o;
static AirStatement s;
static AirReceipt result;
static AirCircuit *c;
static AirMain *main_rows;
static AirLookup *lookups;
static AirFault fault_at;
static const ZkE pole = {{3}, {1}};

static void build_trace(void)
{
    EXPECT(air_commit(&w, &o, &s, &result) == AIR_OK);
    EXPECT(air_compile(&s, c) == AIR_OK);
    EXPECT(air_trace(c, &w, main_rows) == AIR_OK);
}

static unsigned first_row(AirOp op)
{
    unsigned i;
    for (i = 0; i < c->shape.m; ++i)
        if (c->row[i].op == op)
            return i;
    EXPECT(0);
    return 0;
}

static void valid(void)
{
    EXPECT(air_lookup(c, main_rows, pole, lookups, &fault_at) == AIR_OK);
    EXPECT(air_audit(c, main_rows, lookups, pole, &fault_at) == AIR_OK);
}

static void bad(unsigned row)
{
    EXPECT(air_audit(c, main_rows, lookups, pole, &fault_at) == AIR_CONSTRAINT);
    EXPECT(fault_at.row == row && fault_at.identity != 0);
}

static void check_digest(unsigned row, const char *want)
{
    ZkDigest h = {{0}};
    unsigned i;
    for (i = 0; i < 256; ++i)
        h.bytes[i/8] |= main_rows[row].x[i].v << (i%8);
    expect_hash(h, want);
}

static void faults(void)
{
    unsigned r, e;
    AirPort saved;
    AirFixed fixed;
    AirEval eval;
    example(&w, &o, 1);
    build_trace();
    EXPECT(c->shape.used == 1127 && c->shape.m == 2048);
    check_digest(c->command[0], "ad5c3bb57f9a360e3f39f479dcc46c82f2c6e7df7239eaf062e97a713a95a669");
    check_digest(c->key[3], "b70a4623b209e6611d60958c7db9da3e7c5a54309c46bbebf769fd97c1d80b9b");
    check_digest(c->output, "072326e24de11eb0f03c602f1f69e615feb9b6c48ec20b7e8a88c7f107dcaf5d");
    valid();
    EXPECT(air_lookup(c, main_rows, (ZkE){{256},{0}}, lookups, &fault_at)
           == AIR_DENOMINATOR && fault_at.row == 0);
    valid();
    saved = c->row[0].port[0];
    EXPECT(saved.id == 1 && saved.weight == -1);
    c->row[0].port[0].weight = -2;
    EXPECT(air_lookup(c, main_rows, pole, lookups, &fault_at) == AIR_BALANCE);
    c->row[0].port[0] = saved;
    valid();
    main_rows[0].x[1].v = 2;
    bad(0);
    main_rows[0].x[1].v = 0;
    lookups[0].y[136].a.v = 1;
    bad(0);
    lookups[0].y[136].a.v = 0;
    r = first_row(AIR_ROUND);
    EXPECT(r == 10);
    main_rows[r].x[AIR_V].v ^= 1;
    bad(r-1);
    main_rows[r].x[AIR_V].v ^= 1;
    air_fixed(c, r, &fixed);
    fixed.v[AIR_ROUND].v = 0;
    eval = air_eval(c, &fixed, main_rows+r, main_rows+r+1, lookups+r, lookups+r+1,
                    pole, NULL);
    EXPECT(eval.failed && eval.count > 4000 && eval.count <= AIR_IDENTITIES);
    main_rows[c->shape.used].x[0].v = 1;
    bad(c->shape.used);
    main_rows[c->shape.used].x[0].v = 0;
    e = first_row(AIR_EVENT);
    EXPECT(e == 1119);
    strcpy(w.visits, "+0+1-0-1+2-2+3-3");
    build_trace();
    EXPECT(air_lookup(c, main_rows, pole, lookups, &fault_at) == AIR_OK);
    bad(e+1);
    strcpy(w.visits, "+0-0+1+2-2-1+3-3");
    o.step[0].decision = AIR_HIT;
    build_trace();
    EXPECT(air_lookup(c, main_rows, pole, lookups, &fault_at) == AIR_OK);
    bad(first_row(AIR_COMPARE)+7);
    w.cache[0] = (AirEntry){1, result.snapshot[0], result.binding[0]};
    build_trace();
    valid();
    w.cache[1] = w.cache[0];
    build_trace();
    EXPECT(air_lookup(c, main_rows, pole, lookups, &fault_at) == AIR_OK);
    bad(first_row(AIR_DISTINCT));
    memset(&w.cache[1], 0, sizeof(w.cache[1]));
    w.cache[0].binding.bytes[0] ^= 1;
    build_trace();
    EXPECT(air_lookup(c, main_rows, pole, lookups, &fault_at) == AIR_OK);
    bad(first_row(AIR_COMPARE));
}

static void boundaries(void)
{
    unsigned i, r, n;
    example(&w, &o, 0);
    build_trace();
    valid();
    example(&w, &o, 1);
    for (i = 0; i < 6; ++i)
        w.file[i].n = i ? 135 : 0;
    build_trace();
    valid();
    r = first_row(AIR_FILE_BLOCK);
    EXPECT(main_rows[r].x[0].v && main_rows[r].x[AIR_V+1].v);
    EXPECT(main_rows[r+26].x[135].v && main_rows[r+26].x[AIR_V+1087].v);
    main_rows[r].x[0].v = 0;
    bad(r);
    w.file[0].n = 136;
    EXPECT(air_trace(c, &w, main_rows) == AIR_FILE);
    w.graph.rule[1].cmd.args[1].kind = ARG_DISCOVER;
    for (i = 0; i < 6; ++i)
        w.file[i].n = 32;
    o.mode = AIR_DIGEST;
    build_trace();
    valid();
    n = c->shape.used;
    EXPECT(memcmp(&result.snapshot[1], &result.key[1], 32));
    o.step[1].found = 2;
    build_trace();
    EXPECT(c->shape.used == n);
    valid();
    for (i = 0; i < 4; ++i)
        EXPECT(!memcmp(&result.key[i].bytes, &result.snapshot[i].bytes, 32) == (i != 1));
    w.graph.rule[1].cmd.args[3] = w.graph.rule[1].cmd.args[1];
    w.graph.rule[1].cmd.argc = 4;
    build_trace();
    valid();
    o.step[1].found = 0;
    build_trace();
    valid();
}

static void decisions(void)
{
    unsigned i, compare, event;
    example(&w, &o, 1);
    build_trace();
    for (i = 0; i < 4; ++i) {
        w.cache[i+4] = (AirEntry){1,result.snapshot[i],result.binding[i]};
        o.step[i].decision = AIR_HIT;
    }
    build_trace();
    valid();
    compare = first_row(AIR_COMPARE);
    EXPECT(compare == 1087);
    o.step[0].decision = AIR_RUN;
    build_trace();
    EXPECT(air_lookup(c, main_rows, pole, lookups, &fault_at) == AIR_OK);
    bad(compare+7);
    o.force = o.repeat = 1;
    for (i = 0; i < 4; ++i)
        o.step[i].decision = AIR_REPEAT;
    build_trace();
    valid();
    w.graph.rule[0].cmd.tool.deterministic = 0;
    build_trace();
    valid();
    w.cache[0].snapshot.bytes[0] = 1;
    build_trace();
    EXPECT(air_lookup(c, main_rows, pole, lookups, &fault_at) == AIR_OK);
    bad(1);
    w.cache[0].snapshot.bytes[0] = 0;
    build_trace();
    valid();
    event = first_row(AIR_EVENT);
    main_rows[event].x[AE_DONE] = (ZkFp){1};
    bad(event);
    main_rows[event].x[AE_DONE] = (ZkFp){0};
    main_rows[event+7].x[AE_FINISH+3].v = 0;
    bad(event+7);
    main_rows[event+7].x[AE_FINISH+3].v = 1;
    valid();
    memset(w.visits, '+', sizeof(w.visits));
    EXPECT(air_trace(c, &w, main_rows) == AIR_WITNESS);
    strcpy(w.visits, "+0-0+1+2-2-1+3");
    EXPECT(air_trace(c, &w, main_rows) == AIR_WITNESS);
}

static void slots(void)
{
    BuildGraph *g = &w.graph;
    unsigned i, event;
    example(&w, &o, 1);
    g->workers = g->worker_cap = g->count = g->capacity = 8;
    for (i = 0; i < 8; ++i) {
        BuildRule *rule = g->rule+i;
        *rule = g->rule[0];
        snprintf(rule->outputs->path, sizeof(rule->outputs->path), "obj/%u", i);
        rule->cmd.args[1].loc = rule->outputs[0];
        o.step[i].decision = AIR_RUN;
    }
    strcpy(w.visits, "+0+1+2+3+4+5+6+7-0-1-2-3-4-5-6-7");
    build_trace();
    valid();
    event = first_row(AIR_EVENT);
    for (i = 0; i < 8; ++i) {
        EXPECT(main_rows[event+8].x[AE_BUSY+i].v == 1);
        w.cache[i] = (AirEntry){1,result.snapshot[i],result.binding[i]};
        o.step[i].decision = AIR_HIT;
    }
    build_trace();
    valid();
    g->workers = 7;
    build_trace();
    EXPECT(air_lookup(c, main_rows, pole, lookups, &fault_at) == AIR_OK);
    bad(event+8);
    *g->rule = g->rule[1];
    o.step[1].decision = AIR_SKIP;
    memset(w.cache, 0, sizeof(w.cache));
    o.step[0].decision = AIR_RUN;
    for (i = 2; i < 8; ++i)
        o.step[i].decision = AIR_RUN;
    strcpy(w.visits, "+0+2+3+4+5+6+7-0-2-3-4-5-6-7");
    build_trace();
    EXPECT(c->index.jobs == 7 && c->public.graph.key[1] == 0);
    valid();
    w.visits[1] = '1';
    build_trace();
    EXPECT(air_lookup(c, main_rows, pole, lookups, &fault_at) == AIR_OK);
    bad(first_row(AIR_EVENT));
}

static void wide(void)
{
    BuildRule *r;
    BuildCmd *cmd;
    AirShape shape;
    AirCommand full;
    unsigned i;
    example(&w, &o, 1);
    w.graph.count = w.graph.capacity = 1;
    for (i = 1; i < 4; ++i)
        o.step[i].decision = AIR_SKIP;
    strcpy(w.visits, "+0-0");
    r = w.graph.rule;
    cmd = &r->cmd;
    r->count = cmd->envc = 8;
    cmd->argc = 16;
    for (i = 0; i < 8; ++i) {
        BuildArg *a = cmd->args+i;
        a->kind = ARG_READ;
        a->loc.source = 1;
        snprintf(a->loc.path, sizeof(a->loc.path), "src/%u", i);
        a += 8;
        a->kind = ARG_WRITE;
        a->loc.source = 0;
        snprintf(a->loc.path, sizeof(a->loc.path), "obj/%u", i);
        r->outputs[i] = a->loc;
        snprintf(cmd->env[i].name, sizeof(cmd->env[i].name), "K%u", i);
        memset(cmd->env[i].value, 'A'+i, 63);
        cmd->env[i].value[63] = 0;
    }
    EXPECT(air_command(r, &full) && full.n == 68+8*73+4+16*17+4+8*13);
    build_trace();
    expect_hash(result.command[0], "ded78b6fc8c2da93991839e950336e376b8932c0e10346211ceadc0e7e6dbe52");
    check_digest(c->command[0], "ded78b6fc8c2da93991839e950336e376b8932c0e10346211ceadc0e7e6dbe52");
    EXPECT(c->index.sources == 8 && c->index.files == 16);
    EXPECT(c->shape.used == 1485 && c->shape.m == 2048);
    valid();
    cmd->args[15].kind = ARG_READ;
    cmd->args[15].loc.source = 1;
    strcpy(cmd->args[15].loc.path, "src/8");
    EXPECT(air_count(&w.graph, &shape) == AIR_SOURCES);
}

static void work(void)
{
    unsigned i;
    AirTraceWork actual;
    example(&w, &o, 1);
    build_trace();
    /* One equal limb, a different snapshot and no hit. Neither a
       partial match nor a longer secret input can save a field call. */
    w.cache[0].valid = 1;
    memcpy(w.cache[0].snapshot.bytes, &result.snapshot[0], 4);
    for (i = 0; i < 2; ++i) {
        if (i) {
            w.file[0].n = 135;
            w.file[4].n = 0;
            w.cache[0].snapshot.bytes[0] ^= 1;
        }
        build_trace();
        EXPECT(air_trace_work(c, &w, main_rows, &actual) == AIR_OK);
        printf("s9 trace %u inversions %llu file cells %llu rounds %llu\n",
               i, (unsigned long long)actual.inversions, (unsigned long long)actual.file_cells,
               (unsigned long long)actual.rounds);
        EXPECT(actual.inversions == 484 && actual.file_cells == 816 && actual.rounds == 984);
        valid();
    }
}

int main(void)
{
    c = malloc(sizeof(*c));
    main_rows = calloc(AIR_ROWS_MAX, sizeof(*main_rows));
    lookups = calloc(AIR_ROWS_MAX, sizeof(*lookups));
    EXPECT(c && main_rows && lookups);
    work();
    wide();
    faults();
    boundaries();
    decisions();
    slots();
    puts("s9 visits: ok (forced repeat, volatile, 8 hits, k=8, k=7 excess and alias)");
    free(lookups);
    free(main_rows);
    free(c);
    puts("s9 rows: ok (SHA3, discovery, lookup, cache, B4, selectors and padding)");
    return 0;
}
