/* The S5 model supplies independent keys for the shared domain.
   Each variation must also differ from every other input record. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include "../src/runtime.h"
#include "files.h"

static BuildGraph graph;
static ModelInput inputs;
static ActionRecord row;
static Digest distinct[64];
static unsigned used, ordinary;

static Digest hash(const char *bytes)
{
    Digest d;
    sha3_256(d.hex, bytes, strlen(bytes));
    return d;
}

static void fresh_key(void)
{
    unsigned i;
    for (i = 0; i < used; ++i)
        NEED(strcmp(row.key.hex, distinct[i].hex));
    NEED(used < 64);
    distinct[used++] = row.key;
}

static void shared(void)
{
    BuildIssue issue;
    Prediction predicted;
    ModelResult result;
    ModelEntry *model = &result.store.entry[0];
    BuildRule *r = &graph.rule[0];
    unsigned i;
    NEED(build_graph(&graph, &issue) == BUILD_OK);
    NEED(model_predict(&graph, &inputs, &predicted));
    NEED(predicted.will == 1);
    NEED(model_run(&graph, &inputs, "+0-0", &result));
    NEED(result.executed == 1 && !result.failed);
    key_fields(r, &row);
    for (i = 0; i < row.inputs; ++i) {
        unsigned j;
        for (j = 0; j < inputs.count; ++j)
            if (same_location(&row.reads[i].loc, &inputs.source[j].loc))
                break;
        NEED(j < inputs.count);
        row.available |= 1u << i;
        row.reads[i].digest = inputs.source[j].digest;
    }
    NEED(key_finish(&row));
    NEED(!strcmp(row.key.hex, model->key.hex));
    NEED(!strcmp(row.command.hex, model->command.hex));
    fresh_key();
    ++ordinary;
}

static void changed_commands(void)
{
    BuildRule *r = &graph.rule[0], saved;
    BuildCmd *c = &r->cmd;
    unsigned i;
    graph.count = graph.capacity = graph.worker_cap = graph.workers = 1;
    c->tool.digest = hash("tool");
    strcpy(c->tool.path, "/tools/cc");
    c->tool.deterministic = 1;
    c->cwd = path_of("obj/work", 0);
    c->seconds = 1;
    c->envc = 1;
    strcpy(c->env[0].name, "CFG");
    strcpy(c->env[0].value, "on");
    c->argc = 6;
    c->args[0].loc = path_of("a", 0);
    c->args[1].loc = path_of("bc", 0);
    inputs.count = 2;
    inputs.source[0].loc = path_of("src/one", 1);
    inputs.source[1].loc = path_of("src/two", 1);
    inputs.source[0].digest = hash("A");
    inputs.source[1].digest = hash("B");
    for (i = 0; i < 3; ++i) {
        c->args[i+2].kind = ARG_READ;
        c->args[i+2].loc = inputs.source[i%2].loc;
    }
    r->count = inputs.outcome[0].count = 2;
    r->outputs[0] = path_of("obj/x", 0);
    r->outputs[1] = path_of("obj/y", 0);
    c->args[5].kind = ARG_WRITE;
    c->args[5].loc = r->outputs[0];
    for (i = 0; i < 2; ++i) {
        inputs.outcome[0].writes[i].loc = r->outputs[i];
        inputs.outcome[0].writes[i].digest = hash("value");
    }
    saved = *r;
    shared();
    for (i = 0; i < 14; ++i) {
        *r = saved;
        switch (i) {
        case 0: c->tool.digest = hash("changed"); break;
        case 1: strcpy(c->tool.path, "/tools/other"); break;
        case 2: c->tool.deterministic = 0; break;
        case 3: c->cwd.source = 1; break;
        case 4: ++c->seconds; break;
        case 5: ++c->stdout_cap; break;
        case 6: ++c->stderr_cap; break;
        case 7: strcpy(c->env[0].name, "C"); strcpy(c->env[0].value, "FGon"); break;
        case 8: strcpy(c->env[0].value, "off"); break;
        case 9: strcpy(c->args[0].loc.path, "ab"); strcpy(c->args[1].loc.path, "c"); break;
        case 10: c->args[5].kind = ARG_LITERAL; break;
        case 11: c->args[4].loc = c->args[3].loc; break;
        case 12: r->outputs[0] = saved.outputs[1]; r->outputs[1] = saved.outputs[0]; break;
        case 13: inputs.source[1].digest = hash("new"); break;
        }
        shared();
    }
    *r = saved;
}

static void discovery_keys(void)
{
    BuildRule *r = &graph.rule[0];
    Digest probe;
    r->cmd.args[2].kind = ARG_DISCOVER;
    r->cmd.args[3].kind = ARG_DISCOVER;
    key_fields(r, &row);
    NEED(row.inputs == 3 && row.candidates == 3);
    NEED(!key_finish(&row));
    row.available = 7;
    row.reads[0].digest = row.reads[2].digest = hash("A");
    row.reads[1].digest = hash("new");
    NEED(key_finish(&row));
    fresh_key();
    probe = row.snapshot;
    row.found = 1;
    NEED(key_finish(&row) && !strcmp(row.snapshot.hex, probe.hex));
    fresh_key();
    row.found = 2;
    NEED(key_finish(&row));
    fresh_key();
    row.found = 3;
    NEED(key_finish(&row));
    fresh_key();
    row.found = 4;
    NEED(!key_finish(&row));
    row.found = 1;
    row.available = 6;
    NEED(!key_finish(&row));
    row.found = 2;
    NEED(key_finish(&row) && strcmp(row.snapshot.hex, probe.hex));
    fresh_key();
    row.available = 7;
    row.reads[0].digest = hash("changed candidate");
    NEED(key_finish(&row) && strcmp(row.snapshot.hex, probe.hex));
    fresh_key();
}

int main(void)
{
    changed_commands();
    discovery_keys();
    NEED(ordinary == 15 && used == 21);
    puts("s6 keys: ok (15 independent S5 matches, 6 discovery records, 21 distinct keys)");
    return 0;
}
