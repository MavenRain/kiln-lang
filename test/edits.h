/* Exact CLI transcripts for the checked S5 diamond. Derive the keys
   from the pure model and give the output bytes independently. */
#ifndef KILN_TEST_EDITS_H
#define KILN_TEST_EDITS_H

static const char *const objects[] = {"obj/a.o", "obj/b.o", "obj/c.o", "obj/app"};

static void read_file(BuildCmd *cmd, const char *name, int source)
{
    BuildArg *arg = &cmd->args[cmd->argc++];
    arg->kind = ARG_READ;
    arg->loc = path_of(name, source);
}

static void sample_diamond(const ModelStore *old, ModelResult *result,
                           const char *comment, const char **bytes, unsigned ran)
{
    BuildGraph g = {0};
    BuildIssue issue;
    ModelInput input = {0};
    Prediction p;
    unsigned i;
    g.count = g.capacity = 4;
    g.workers = g.worker_cap = 2;
    input.prior = *old;
    input.count = 2;
    input.source[0].loc = path_of("src/seed.c", 1);
    input.source[1].loc = path_of("src/comment.c", 1);
    sha3_256(input.source[0].digest.hex, "A", 1);
    sha3_256(input.source[1].digest.hex, comment, strlen(comment));
    read_file(&g.rule[0].cmd, "src/seed.c", 1);
    read_file(&g.rule[1].cmd, objects[0], 0);
    read_file(&g.rule[1].cmd, "src/comment.c", 1);
    read_file(&g.rule[2].cmd, objects[0], 0);
    read_file(&g.rule[3].cmd, objects[1], 0);
    read_file(&g.rule[3].cmd, objects[2], 0);
    for (i = 0; i < 4; ++i) {
        BuildRule *r = &g.rule[i];
        BuildArg *a = &r->cmd.args[r->cmd.argc++];
        sample_cmd(&r->cmd);
        r->count = 1;
        a->kind = ARG_WRITE;
        a->loc = r->outputs[0] = path_of(objects[i], 0);
        input.outcome[i].count = 1;
        input.outcome[i].writes[0].loc = a->loc;
        sha3_256(input.outcome[i].writes[0].digest.hex, bytes[i], strlen(bytes[i]));
    }
    NEED(build_graph(&g, &issue) == BUILD_OK);
    NEED(model_predict(&g, &input, &p));
    NEED(p.will == (ran == 15 ? 1 : 2) && p.may == (ran == 15 ? 14 : 8));
    NEED(p.hit == (ran == 15 ? 0 : 5) && !p.blocked);
    NEED(model_run(&g, &input, "+0-0+1-1+2-2+3-3", result));
    NEED(!result->failed && result->executed == ran && result->hits == (15 ^ ran));
}

static void edit_reason(char *buf, unsigned cap, const ModelResult *result, unsigned i)
{
    const ModelReason *r = &result->reason[i];
    if (r->kind == NO_ENTRY) {
        snprintf(buf, cap, "%s", NONE);
    } else if (r->kind == HIT) {
        snprintf(buf, cap, "{\"Hit\":\"%s\"}", result->store.entry[i].key.hex);
    } else {
        const char *what;
        if (r->kind == SOURCE_CHANGED)
            what = "\"SourceChanged\",\"name\":\"source/src/comment.c\"";
        else if (r->kind == UPSTREAM_CHANGED)
            what = "\"UpstreamChanged\",\"name\":\"output/obj/b.o\",\"rule\":\"b\"";
        else {
            NEED(r->kind == TOOL_CHANGED);
            what = "\"ToolChanged\",\"name\":\"/tools/cc\"";
        }
        snprintf(buf, cap, "{\"Miss\":{\"reason\":%s,\"old\":\"%s\",\"new\":\"%s\"}}",
                 what, r->old.hex, r->now.hex);
    }
}

#define WHY_APP "{\"schema\":\"kiln-explain-v1\",\"target\":\"all\",\"location\":\"output/obj/app\",\"tree\":"
#define RULE(N,S) "{\"slot\":" N ",\"rule\":\"" S "\",\"decision\":"
#define REUSED "{\"Hit\":\"%s\"}"
#define A_HIT RULE("0","a") REUSED ",\"parents\":[]}"
#define B_HIT RULE("1","b") REUSED ",\"parents\":[" A_HIT "]}"
#define C_HIT RULE("2","c") REUSED ",\"parents\":[" A_HIT "]}"

static void public_hit(const ModelStore *s)
{
    snprintf(expected, sizeof(expected),
             WHY_APP RULE("3","d") REUSED ",\"parents\":[" B_HIT "," C_HIT "]}}\n",
             s->entry[3].key.hex, s->entry[1].key.hex, s->entry[0].key.hex,
             s->entry[2].key.hex, s->entry[0].key.hex);
    invoke("explain", NULL, diamond, "all", "output/obj/app", 0, expected, "");
}

static void public_miss(const ModelResult *r, int changed_tool)
{
    char reason[512];
    const char *path = changed_tool ? "output/obj/a.o" : "output/obj/b.o";
    edit_reason(reason, sizeof(reason), r, changed_tool ? 0 : 1);
    if (changed_tool) {
        NEED(r->reason[0].kind == TOOL_CHANGED);
        snprintf(expected, sizeof(expected),
                 "{\"schema\":\"kiln-explain-v1\",\"target\":\"all\",\"location\":\"%s\","
                 "\"tree\":" RULE("0","a") "%s,\"parents\":[]}}\n", path, reason);
    } else {
        NEED(r->reason[1].kind == SOURCE_CHANGED);
        snprintf(expected, sizeof(expected),
                 "{\"schema\":\"kiln-explain-v1\",\"target\":\"all\",\"location\":\"%s\","
                 "\"tree\":" RULE("1","b") "%s,\"parents\":[" A_HIT "]}}\n",
                 path, reason, r->store.entry[0].key.hex);
    }
    invoke("explain", NULL, diamond, "all", path, 0, expected, "");
}

static void public_build(const ModelResult *r, unsigned ran, const char **bytes)
{
    unsigned i, n = ran == 15 ? 4 : ran == 2 ? 1 : 2;
    int used = snprintf(expected, sizeof(expected),
                        "{\"schema\":\"kiln-build-v1\",\"target\":\"all\",\"slots\":" ALL
                        ",\"status\":\"Ok\",\"starts\":%u,\"executed\":%s,\"hit\":%s,\"steps\":[",
                        n, ran == 15 ? "[0,1,2,3]" : ran == 2 ? "[1]" : "[1,3]",
                        ran == 15 ? "[]" : ran == 2 ? "[0,2,3]" : "[0,2]");
    for (i = 0; i < 4; ++i) {
        char reason[512];
        unsigned started = (ran >> i) & 1;
        const ModelEntry *e = &r->store.entry[i];
        edit_reason(reason, sizeof(reason), r, i);
        NEED(used > 0 && used < (int)sizeof(expected) - 1024);
        used += snprintf(expected + used, sizeof(expected) - used,
                         "%s{\"slot\":%u,\"status\":\"Ok\",\"starts\":%u,\"decision\":%s,"
                         "\"key\":\"%s\",\"outputs\":[[\"output/%s\",\"%s\"]],\"process\":%s}",
                         i ? "," : "", i, started, reason, e->key.hex, objects[i],
                         e->outputs[0].digest.hex, started ? "{\"Exit\":[0,\"\",\"\"]}" : "null");
    }
    strcat(expected, "]}\n");
    invoke("build", NULL, diamond, "all", NULL, 0, expected, "");
    starts += n;
    for (i = 0; i < 4; ++i) {
        char path[96];
        Digest d;
        snprintf(path, sizeof(path), "output/%s", objects[i]);
        exact_file(root, path, bytes[i], strlen(bytes[i]));
        NEED(fs_digest(root, path, &d) == FS_OK);
        NEED(!strcmp(d.hex, r->store.entry[i].outputs[0].digest.hex));
    }
}

static void compare_edits(const char *base)
{
    static const char *const comments[] = {"B#old", "B#new", "C#new", "C#new"};
    static const unsigned masks[] = {15, 2, 10, 15};
    ModelStore history = {0}, empty = {0};
    int live = test_tree(base);
    char original[sizeof(workspace)];
    unsigned phase, fresh;
    strcpy(original, workspace);
    memset(&stored, 0, sizeof(stored));
    for (phase = 0; phase < 4; ++phase) {
        const char *bytes[] = {"A", phase < 2 ? "AB" : "AC", "A", phase < 2 ? "ABA" : "ACA"};
        const char *program = phase == 3 ? "build/test-tool2" : "build/test-tool";
        NEED(fs_digest(here, program, &tool) == FS_OK);
        for (fresh = 0; fresh <= 1; ++fresh) {
            unsigned ran = fresh ? 15 : masks[phase];
            ModelResult r;
            if (fresh)
                root = test_tree(base);
            else {
                root = live;
                strcpy(workspace, original);
            }
            snprintf(db, sizeof(db), "%s/code.db", workspace);
            snprintf(diamond, sizeof(diamond), "%s/s5/diamond.kiln", workspace);
            NEED(fs_copy(here, program, root, "bin/tools/cc", 0700, &tool) == FS_OK);
            fixture("test/s5/Model.kiln", "s5/Model.kiln", 1);
            fixture("test/s5/diamond.kiln", "s5/diamond.kiln", 0);
            put_bytes(root, "source/src/seed.c", "A", 1);
            put_bytes(root, "source/src/comment.c", comments[phase], strlen(comments[phase]));
            sample_diamond(fresh ? &empty : &history, &r, comments[phase], bytes, ran);
            snprintf(expected, sizeof(expected),
                     "{\"schema\":\"kiln-dry-v1\",\"target\":\"all\",\"slots\":" ALL
                     ",\"hit\":%s,\"will-run\":%s,\"may-run\":%s,\"blocked\":[],\"faults\":[]}\n",
                     ran == 15 ? "[]" : "[0,2]", ran == 15 ? "[0]" : "[1]",
                     ran == 15 ? "[1,2,3]" : "[3]");
            invoke("dry-run", NULL, diamond, "all", NULL, 0, expected, "");
            if (!fresh && phase) {
                public_miss(&r, phase == 3);
                if (phase == 1)
                    invoke("impact", NULL, diamond, "all", "source/src/comment.c", 0,
                           "{\"schema\":\"kiln-impact-v1\",\"target\":\"all\","
                           "\"location\":\"source/src/comment.c\",\"slots\":" ALL
                           ",\"reachable\":[1,3]}\n", "");
                if (phase == 2)
                    NEED(r.reason[3].kind == UPSTREAM_CHANGED);
            }
            public_build(&r, ran, bytes);
            if (fresh) {
                NEED(model_equal(&history, &r.store));
                NEED(!close(root));
            } else {
                public_hit(&r.store);
                history = r.store;
            }
        }
    }
    NEED(!close(live));
}

#endif
