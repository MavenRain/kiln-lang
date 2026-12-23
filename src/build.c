/* Each build type is a compact family of nullary cells with the S3
   write monoid. The only constructors validate complete labels.
   Internal products and strings have no eliminator at a build type. */
#include "build.h"
#include "air.h"

#include <stdio.h>
#include <string.h>

typedef enum {
    ROOT_LABEL, LOC_LABEL, DIGEST_LABEL, TOOL_LABEL, LIMIT_LABEL,
    BINDING_LABEL, SETTINGS_LABEL, ARG_LABEL, OUTPUT_LABEL, CMD_LABEL,
    RULE_LABEL, GRAPH_LABEL, RUN_LABEL, INPUT_LABEL, SOURCE_LABEL,
    OUTLET_LABEL, INLET_LABEL, LAUNCH_LABEL, DELIVERY_LABEL, OCCUPANT_LABEL,
    KEY_LABEL, ACT_LABEL, FS_LABEL, NAME_LABEL, PROC_LABEL, EXIT_LABEL,
    SIGNAL_LABEL, ARM_LABEL
} Sort;

typedef enum {
    T_ROOT, T_LOC, T_DIGEST, T_TOOL, T_LIMITS, T_BINDING, T_SETTINGS,
    T_ARG, T_OUTPUT, T_CMD, T_RULE, T_GRAPH, T_RUN, T_INPUT, T_SOURCE,
    T_OUTLET, T_INLET, T_LAUNCH, T_DELIVERY, T_OCCUPANT,
    C_SOURCE_ROOT, C_OUTPUT_ROOT, C_LOC, C_DIGEST, C_PROGRAM, C_LIMITS,
    C_BINDING, C_SETTINGS, C_LITERAL, C_READ, C_WRITE, C_OUTPUT, C_PACK,
    C_COMMAND, C_ACTION, C_GRAPH, C_SCHEDULE,
    O_ACTIONS, O_DEPS, O_EVENTS, C_INPUT, C_SOURCE, C_OUTLET, C_INLET,
    C_LAUNCH, C_DELIVERY, C_OCCUPANT, O_RANK_CUT, O_OWNER_CUT, O_ORIGIN_CUT, O_START_CUT,
    O_GRAPH_OF, O_RUN_OF, O_KEY_OF, O_FINISH_CUT, O_LANE_CUT, O_SITE,
    O_COMMAND_OF, O_READ_VALUES, O_OTHER_WRITES, O_FINISH_STORE, O_WORKER_CUT,
    T_KEY, C_KEY, O_IS_SOME, T_ACT, T_FS, T_NAME, T_PROC, T_RESULT, T_CAPPED,
    C_DISCOVER, E_READ, E_DIGEST, E_LIST, E_WRITE, E_REMOVE, E_SPAWN,
    T_EXIT, T_SIGNAL, T_ARM, C_EXIT_CODE, C_SIGNAL_NO,
    C_NOT_FOUND, C_NOT_PERMITTED, C_NOT_DIRECTORY, C_NO_SPACE, C_IO, C_OUTSIDE,
    C_EXITED, C_SIGNALLED, C_SPAWN_FAULT, C_TIMED_OUT, C_OUTPUT_OVER,
    C_PROC_EXIT, C_PROC_SIGNAL, C_PROC_FAULT, C_PROC_TIMEOUT, C_PROC_OVER,
    O_PROC_ARM, O_PROC_VALUE
} Builder;

typedef struct {
    const char *name;
    Builder fn;
    unsigned n;
} Entry;

static const Entry entries[] = {
    {"Root", T_ROOT, 0}, {"Loc", T_LOC, 1}, {"Digest", T_DIGEST, 0},
    {"Tool", T_TOOL, 0}, {"Limits", T_LIMITS, 0}, {"Binding", T_BINDING, 0},
    {"Settings", T_SETTINGS, 0}, {"Arg", T_ARG, 0}, {"Output", T_OUTPUT, 0},
    {"Cmd", T_CMD, 0}, {"Rule", T_RULE, 0}, {"Graph", T_GRAPH, 2},
    {"Run", T_RUN, 2},
    {"sourceRoot", C_SOURCE_ROOT, 1}, {"outputRoot", C_OUTPUT_ROOT, 1},
    {"loc", C_LOC, 2}, {"digest", C_DIGEST, 1}, {"program", C_PROGRAM, 3},
    {"limits", C_LIMITS, 3}, {"binding", C_BINDING, 2},
    {"settings", C_SETTINGS, 3}, {"literal", C_LITERAL, 1},
    {"readArg", C_READ, 1}, {"writeArg", C_WRITE, 1}, {"output", C_OUTPUT, 1},
    {"packArg", C_PACK, 1},
    {"command", C_COMMAND, 3}, {"action", C_ACTION, 2}, {"graph", C_GRAPH, 2},
    {"schedule", C_SCHEDULE, 2}, {"actions", O_ACTIONS, 1},
    {"dependencies", O_DEPS, 2}, {"events", O_EVENTS, 1},
    {"Input", T_INPUT, 0}, {"SourceFile", T_SOURCE, 0},
    {"Outlet", T_OUTLET, 2}, {"Inlet", T_INLET, 2},
    {"Launch", T_LAUNCH, 2}, {"Delivery", T_DELIVERY, 2},
    {"Occupant", T_OCCUPANT, 2}, {"occupant", C_OCCUPANT, 2},
    {"input", C_INPUT, 1}, {"sourceFile", C_SOURCE, 1},
    {"outlet", C_OUTLET, 2}, {"inlet", C_INLET, 2},
    {"launch", C_LAUNCH, 2}, {"delivery", C_DELIVERY, 2},
    {"rankCut", O_RANK_CUT, 2}, {"ownerCut", O_OWNER_CUT, 1},
    {"originCut", O_ORIGIN_CUT, 1}, {"startCut", O_START_CUT, 1},
    {"graphOf", O_GRAPH_OF, 1}, {"runOf", O_RUN_OF, 1}, {"keyOf", O_KEY_OF, 1},
    {"finishCut", O_FINISH_CUT, 1}, {"laneCut", O_LANE_CUT, 2},
    {"site", O_SITE, 1}, {"commandOf", O_COMMAND_OF, 1},
    {"readValues", O_READ_VALUES, 3}, {"otherWrites", O_OTHER_WRITES, 3},
    {"finishStore", O_FINISH_STORE, 3}, {"workerCut", O_WORKER_CUT, 1},
    {"ActionKey", T_KEY, 0}, {"actionKey", C_KEY, 1}, {"isSome", O_IS_SOME, 1},
    {"Act", T_ACT, 1}, {"FsErr", T_FS, 0}, {"FileName", T_NAME, 0},
    {"ProcResult", T_PROC, 2}, {"Result", T_RESULT, 2}, {"Capped", T_CAPPED, 2},
    {"discoverArg", C_DISCOVER, 1}, {"read", E_READ, 3},
    {"fileDigest", E_DIGEST, 2}, {"list", E_LIST, 3}, {"write", E_WRITE, 3},
    {"remove", E_REMOVE, 2}, {"spawn", E_SPAWN, 1},
    {"ExitCode", T_EXIT, 0}, {"SignalNo", T_SIGNAL, 0}, {"ProcArm", T_ARM, 0},
    {"exitCode", C_EXIT_CODE, 1}, {"signalNo", C_SIGNAL_NO, 1},
    {"NotFound", C_NOT_FOUND, 0}, {"NotPermitted", C_NOT_PERMITTED, 0},
    {"NotDirectory", C_NOT_DIRECTORY, 0}, {"NoSpace", C_NO_SPACE, 0},
    {"Io", C_IO, 0}, {"OutsideRoot", C_OUTSIDE, 0},
    {"Exited", C_EXITED, 0}, {"Signalled", C_SIGNALLED, 0},
    {"SpawnFault", C_SPAWN_FAULT, 0}, {"TimedOut", C_TIMED_OUT, 0},
    {"OutputOver", C_OUTPUT_OVER, 0}, {"exited", C_PROC_EXIT, 3},
    {"signalled", C_PROC_SIGNAL, 3}, {"spawnFault", C_PROC_FAULT, 1},
    {"timedOut", C_PROC_TIMEOUT, 2}, {"outputOver", C_PROC_OVER, 0},
    {"procArm", O_PROC_ARM, 1}, {"procValue", O_PROC_VALUE, 1}
};

static const Entry *entry(Text name)
{
    unsigned i;
    for (i = 0; i < sizeof(entries) / sizeof(entries[0]); ++i)
        if (named(name, entries[i].name))
            return &entries[i];
    return NULL;
}

int build_name(Text name)
{
    return entry(name) != NULL;
}

static int has_sort(Schema *p, Sort sort)
{
    return p && p->shape == BUILDS && p->bound == (unsigned)sort;
}

unsigned build_width(Schema *p)
{
    if (has_sort(p, FS_LABEL))
        return 6;
    if (has_sort(p, ARM_LABEL))
        return 5;
    return ALPHABET_BOUND + 1;
}

int build_item_type(Kind kind, Schema *p)
{
    return has_sort(p, kind == TOOL ? TOOL_LABEL :
                       kind == RULE ? RULE_LABEL : GRAPH_LABEL);
}

/* A constructor can fail after imports have loaded other files. Keep
   generated messages alive after the session and kernel are freed. */
void keep_diagnostic(File *file)
{
    Diagnostic *d = &file->error;
    if (!d->code)
        return;
    if (d->message != file->detail) {
        snprintf(file->detail, sizeof(file->detail), "%s", d->message);
        d->message = file->detail;
    }
    if (d->hint != file->advice) {
        snprintf(file->advice, sizeof(file->advice), "%s", d->hint);
        d->hint = file->advice;
    }
}

static Schema *build_schema(Kernel *k, Sort sort, unsigned n, unsigned workers,
                            const Text *root)
{
    Schema *p = make_schema(k, BUILDS, NULL, NULL, sort);
    p->inputs[0] = n;
    p->inputs[1] = workers;
    if (root) {
        p->fields = finite_space(k, sizeof(Column));
        p->fields->name = *root;
    }
    if (sort == DIGEST_LABEL || sort == KEY_LABEL)
        p->count = formula(k, POWER, natural(k, 256), natural(k, 32));
    else if (sort == FS_LABEL || sort == ARM_LABEL)
        p->count = natural(k, build_width(p));
    else if (sort == EXIT_LABEL || sort == SIGNAL_LABEL)
        p->count = natural(k, sort == EXIT_LABEL ? 256 : 255);
    else if (sort == LIMIT_LABEL)
        p->count = formula(k, TIMES, natural(k, 65535),
                           formula(k, POWER, natural(k, 65536), natural(k, 2)));
    else if (sort >= OUTLET_LABEL && sort <= OCCUPANT_LABEL && !n)
        p->count = natural(k, 0);
    else if (sort == ROOT_LABEL) {
        Count *alphabet = natural(k, BUILD_ALPHABET);
        Count *tail = formula(k, TIMES, formula(k, POWER, alphabet, natural(k, 3)),
                              formula(k, SERIES, alphabet, natural(k, 13)));
        /* One role bit. Exclude the one and two dot names. */
        p->count = formula(k, TIMES, natural(k, 2),
                           formula(k, PLUS, natural(k, 64 + 4224), tail));
    } else if ((sort == GRAPH_LABEL || sort == RUN_LABEL) && !n)
        p->count = natural(k, workers);
    else {
        p->count = finite_space(k, sizeof(Count));
        p->count->form = sort == LOC_LABEL ? LOC_SIZE : BUILD_SIZE;
        if (sort != LOC_LABEL)
            p->count->trace = p;
    }
    return p;
}

static Schema *simple(Kernel *k, Sort sort)
{
    return build_schema(k, sort, 0, 0, NULL);
}

static Value *packed(Kernel *k, Value *x, Value *y)
{
    return node_value(k, F_PAIR, x, y, NULL);
}

static Value *label(Kernel *k, const char *str)
{
    Value *v = literal(k, L_LABEL);
    size_t n = strlen(str);
    char *copy = finite_space(k, n + 1);
    memcpy(copy, str, n);
    v->literal->label = finite_space(k, sizeof(Text));
    *v->literal->label = (Text){copy, n};
    return v;
}

static const char *bytes_of(Value *v)
{
    return v->literal->label->data;
}

static unsigned number_of(Value *v)
{
    Text t = v->literal->number->digits;
    size_t i;
    unsigned n = 0;
    for (i = 0; i < t.len; ++i)
        n = 10 * n + t.data[i] - '0';
    return n;
}

static int closed(Kernel *k, Value *v)
{
    int ok;
    if (is_literal(v, L_NUMBER) || is_literal(v, L_LABEL) || is_op(v, F_NIL))
        return 1;
    if (!is_op(v, F_PAIR) && !is_op(v, F_CONS))
        return 0;
    enter(k);
    ok = closed(k, v->a) && closed(k, v->b);
    leave(k);
    return ok;
}

static Value *read_label(Kernel *k, Scope *s, Term *t, Value *type)
{
    Code *e = check(k, s, t, type);
    Value *v = eval(k, e, environment(s));
    if (!closed(k, v))
        fault(k, t->at, "BUILD_OPEN", "open build label",
              "supply closed values to a build constructor");
    return v;
}

static Value *read_sort(Kernel *k, Scope *s, Term *t, Sort sort)
{
    return read_label(k, s, t, quotient(k, simple(k, sort)));
}

static Value *read_list(Kernel *k, Scope *s, Term *t, Sort sort, unsigned limit)
{
    Schema *p = make_schema(k, WORDS, simple(k, sort), NULL, limit);
    return read_label(k, s, t, quotient(k, p));
}

static Judgement record(Kernel *k, Sort sort, Value *data)
{
    return known(k, data, quotient(k, simple(k, sort)));
}

static int letter(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static int digit(char c)
{
    return c >= '0' && c <= '9';
}

static int segment(const char *s, size_t n)
{
    size_t i;
    if (!n || (n == 2 && s[0] == '.' && s[1] == '.'))
        return 0;
    for (i = 0; i < n; ++i)
        if (!letter(s[i]) && !digit(s[i]) && s[i] != '.' && s[i] != '-')
            return 0;
    return 1;
}

/* Normalize dot segments. Count the bounds even on the discarded part. */
static int relative(const char *input, char *out)
{
    unsigned depth = 0;
    size_t used = 0;
    if (strlen(input) > BUILD_TEXT)
        return 0;
    for (;;) {
        const char *slash = strchr(input, '/');
        size_t n = slash ? (size_t)(slash - input) : strlen(input);
        if (++depth > BUILD_DEPTH || !segment(input, n))
            return 0;
        if (n != 1 || *input != '.') {
            if (used)
                out[used++] = '/';
            memcpy(out + used, input, n);
            used += n;
        }
        if (!slash)
            break;
        input = slash + 1;
    }
    out[used] = 0;
    return used != 0;
}

static int string_arg(Kernel *k, Term *t, char *out, size_t max)
{
    Text text;
    size_t i, n = 0;
    if (t->form != ATOM || t->as.atom.kind != STRING)
        return 0;
    text = t->as.atom.text;
    for (i = 1; i + 1 < text.len; ++i) {
        char c = text.data[i];
        spend(k);
        if (n >= max)
            return 0;
        if (c == '\\') {
            c = text.data[++i];
            if (c != '"' && c != '\\')
                return 0;
        }
        out[n++] = c;
    }
    out[n] = 0;
    return 1;
}

static unsigned numeral(Kernel *k, Term *t)
{
    if (t->form != ATOM || t->as.atom.kind != NUMBER)
        mismatch(k, t->at);
    return bounded(k, t->as.atom.text, CAPACITY_BOUND);
}

static Code *loc_type(Kernel *k, Code *root)
{
    Code *p = operation(k, F_LOC_PRESENTATION, root, NULL, NULL);
    return operation(k, F_QUOT, p, NULL, NULL);
}

static Judgement build_type(Kernel *k, Builder fn, Call *c)
{
    static const Sort sorts[] = {
        ROOT_LABEL, LOC_LABEL, DIGEST_LABEL, TOOL_LABEL, LIMIT_LABEL,
        BINDING_LABEL, SETTINGS_LABEL, ARG_LABEL, OUTPUT_LABEL,
        CMD_LABEL, RULE_LABEL, GRAPH_LABEL, RUN_LABEL, INPUT_LABEL,
        SOURCE_LABEL, OUTLET_LABEL, INLET_LABEL, LAUNCH_LABEL, DELIVERY_LABEL, OCCUPANT_LABEL
    };
    unsigned n = 0, w = 0;
    if (fn == T_LOC) {
        Code *r = check(k, c->scope, c->x, quotient(k, simple(k, ROOT_LABEL)));
        return (Judgement){loc_type(k, r), universe_value(k, 0)};
    }
    if (fn == T_GRAPH || fn == T_RUN || fn >= T_OUTLET) {
        n = numeral(k, c->x);
        w = numeral(k, c->y);
        if (n > BUILD_SLOTS || !w || w > BUILD_SLOTS)
            fault(k, c->at, "CAP_EXCEEDED", "invalid build capacity",
                  "use 0 to 8 rule slots and 1 to 8 workers");
    }
    return as_type(k, build_schema(k, sorts[fn], n, w, NULL));
}

static Value *read_loc(Kernel *k, Scope *s, Term *t)
{
    Judgement j = infer(k, s, t);
    Value *v;
    if (!has_sort(schema_of(j.type), LOC_LABEL) &&
        !(is_op(j.type, F_QUOT) && is_op(j.type->a, F_LOC_PRESENTATION)))
        mismatch(k, t->at);
    v = eval(k, j.code, environment(s));
    if (!is_literal(v, L_LABEL))
        fault(k, t->at, "BUILD_OPEN", "open build label",
              "supply closed values to a build constructor");
    return v;
}

static void bad_text(Kernel *k, Position at)
{
    fault(k, at, "BUILD_TEXT", "invalid build literal",
          "use at most 63 printable ASCII bytes");
}

static const char *decl_name(Kernel *k);

static Judgement basic(Kernel *k, Builder fn, Call *c)
{
    char raw[HASH_LEN + 1], name[BUILD_PATH + 2];
    unsigned a, b, d;
    size_t i;
    Scope *s = c->scope;
    Value *x, *y, *z;
    if (fn == C_SOURCE_ROOT || fn == C_OUTPUT_ROOT) {
        name[0] = fn == C_SOURCE_ROOT ? 's' : 'o';
        if (!string_arg(k, c->x, name + 1, BUILD_NAME) ||
            !segment(name + 1, strlen(name + 1)) || !strcmp(name + 1, "."))
            fault(k, c->at, "BUILD_ROOT", "invalid root",
                  "use one name of 1 to 16 bytes");
        return record(k, ROOT_LABEL, label(k, name));
    }
    if (fn == C_LOC) {
        Code *r = check(k, s, c->x, quotient(k, simple(k, ROOT_LABEL)));
        Code *path;
        if (!string_arg(k, c->y, raw, BUILD_TEXT) || !relative(raw, name))
            fault(k, c->at, "BUILD_LOC", "invalid location",
                  "use a bounded relative path without empty or parent segments");
        path = operation(k, F_LOC_VALUE, r, constant(k, label(k, name)), NULL);
        return (Judgement){path, eval(k, loc_type(k, r), environment(s))};
    }
    if (fn == C_DIGEST) {
        if (!string_arg(k, c->x, raw, HASH_LEN) || strlen(raw) != HASH_LEN)
            raw[0] = 0;
        for (i = 0; i < HASH_LEN; ++i)
            if (!digit(raw[i]) && (raw[i] < 'a' || raw[i] > 'f'))
                fault(k, c->at, "BUILD_DIGEST", "invalid digest",
                      "give 64 lower case hex digits");
        return record(k, DIGEST_LABEL, label(k, raw));
    }
    if (fn == C_PROGRAM) {
        name[0] = '/';
        if (!string_arg(k, c->x, raw, BUILD_TEXT + 1) || raw[0] != '/' ||
            !relative(raw + 1, name + 1))
            fault(k, c->at, "BUILD_TOOL", "invalid program location",
                  "give a bounded absolute tool path");
        y = read_sort(k, s, c->y, DIGEST_LABEL);
        z = read_label(k, s, c->z, quotient(k, make_schema(k, LOGICAL, NULL, NULL, 0)));
        return record(k, TOOL_LABEL, packed(k, label(k, name), packed(k, y, z)));
    }
    if (fn == C_LIMITS) {
        a = numeral(k, c->x);
        b = numeral(k, c->y);
        d = numeral(k, c->z);
        if (!a || a > CAPACITY_BOUND || b > CAPACITY_BOUND || d > CAPACITY_BOUND)
            fault(k, c->at, "CAP_EXCEEDED", "invalid command limits",
                  "use 1 to 65535 seconds and 0 to 65535 bytes per stream");
        x = number_value(k, a);
        y = number_value(k, b);
        z = number_value(k, d);
        return record(k, LIMIT_LABEL, packed(k, x, packed(k, y, z)));
    }
    if (fn == C_BINDING) {
        if (!string_arg(k, c->x, name, BUILD_NAME) || !letter(name[0]))
            name[0] = 0;
        for (i = 0; name[i] && (letter(name[i]) || digit(name[i])); ++i)
            spend(k);
        if (!i || name[i])
            fault(k, c->at, "BUILD_ENV", "invalid environment name",
                  "use an identifier of 1 to 16 bytes");
        if (!string_arg(k, c->y, raw, BUILD_TEXT))
            bad_text(k, c->at);
        return record(k, BINDING_LABEL, packed(k, label(k, name), label(k, raw)));
    }
    if (fn == C_SETTINGS) {
        Value *p;
        const char *previous = "";
        x = read_loc(k, s, c->x);
        y = read_sort(k, s, c->y, LIMIT_LABEL);
        z = read_list(k, s, c->z, BINDING_LABEL, BUILD_ENV);
        for (p = z; is_op(p, F_CONS); p = p->b) {
            const char *key = bytes_of(p->a->a);
            if (strcmp(previous, key) >= 0)
                fault(k, c->at, "BUILD_ENV", "invalid environment order",
                      "give each name once in increasing order");
            previous = key;
        }
        return record(k, SETTINGS_LABEL, packed(k, x, packed(k, y, z)));
    }
    if (fn == C_COMMAND) {
        Value *p;
        unsigned packs = 0;
        x = read_sort(k, s, c->x, TOOL_LABEL);
        y = read_sort(k, s, c->y, SETTINGS_LABEL);
        z = read_list(k, s, c->z, ARG_LABEL, BUILD_ARGS);
        for (p = z; is_op(p, F_CONS); p = p->b) {
            spend(k);
            if (number_of(p->a->a) == ARG_PACK && ++packs > 1)
                fault(k, c->at, "CAP_EXCEEDED", "too many source packages",
                      "use at most one packArg per command");
        }
        return record(k, CMD_LABEL, packed(k, x, packed(k, y, z)));
    }
    if (fn == C_LITERAL) {
        if (!string_arg(k, c->x, raw, BUILD_TEXT))
            bad_text(k, c->at);
        x = label(k, raw);
        a = ARG_LITERAL;
    } else {
        x = read_loc(k, s, c->x);
        if ((fn == C_OUTPUT || fn == C_WRITE) && *bytes_of(x) == 's') {
            char *msg = finite_space(k, 512);
            int in_rule = k->action_at.line != 0;
            snprintf(msg, 512, "%s %s writes source %s", in_rule ? "rule" : "item",
                     decl_name(k), bytes_of(x) + 1);
            fault(k, in_rule ? k->action_at : c->at, "OUTPUT_IN_SOURCE", msg,
                  "use an output root");
        }
        if (fn == C_OUTPUT)
            return record(k, OUTPUT_LABEL, x);
        if ((fn == C_DISCOVER || fn == C_PACK) && *bytes_of(x) != 's')
            fault(k, c->at, "BUILD_POINT", "expected a source", "select a source location");
        a = fn == C_WRITE ? ARG_WRITE : fn == C_DISCOVER ? ARG_DISCOVER :
            fn == C_PACK ? ARG_PACK : ARG_READ;
    }
    return record(k, ARG_LABEL, packed(k, number_value(k, a), x));
}

static Location decode_location(Value *loc)
{
    Location result = {0};
    const char *x = bytes_of(loc);
    result.source = *x == 's';
    strcpy(result.path, x + 1);
    return result;
}

/* Read only a checked, closed label. The sizes of the two lists and
   of each string have already been checked at their introductions. */
static void decode_rule(BuildRule *r, Value *value)
{
    Value *cmd = value->a, *tool = cmd->a, *settings = cmd->b->a;
    Value *limits = settings->b->a, *list;
    BuildCmd *c = &r->cmd;
    memset(r, 0, sizeof(*r));
    strcpy(c->tool.path, bytes_of(tool->a));
    strcpy(c->tool.digest.hex, bytes_of(tool->b->a));
    c->tool.deterministic = number_of(tool->b->b);
    c->cwd = decode_location(settings->a);
    c->seconds = number_of(limits->a);
    c->stdout_cap = number_of(limits->b->a);
    c->stderr_cap = number_of(limits->b->b);
    for (list = settings->b->b; is_op(list, F_CONS); list = list->b) {
        BuildBinding *binding = &c->env[c->envc++];
        strcpy(binding->name, bytes_of(list->a->a));
        strcpy(binding->value, bytes_of(list->a->b));
    }
    for (list = cmd->b->b; is_op(list, F_CONS); list = list->b) {
        BuildArg *arg = &c->args[c->argc++];
        arg->kind = number_of(list->a->a);
        if (arg->kind == ARG_LITERAL)
            strcpy(arg->loc.path, bytes_of(list->a->b));
        else
            arg->loc = decode_location(list->a->b);
    }
    for (list = value->b; is_op(list, F_CONS); list = list->b)
        r->outputs[r->count++] = decode_location(list->a);
}

static const char *decl_name(Kernel *k)
{
    char *copy;
    Text name = k->file->current;
    copy = finite_space(k, name.len + 1);
    memcpy(copy, name.data, name.len);
    return copy;
}

static Judgement action(Kernel *k, Call *c)
{
    BuildRule r;
    BuildIssue issue = {0};
    char *msg;
    Value *cmd = read_sort(k, c->scope, c->x, CMD_LABEL);
    Value *list = read_list(k, c->scope, c->y, OUTPUT_LABEL, BUILD_OUTPUTS);
    Value *v = packed(k, cmd, list);
    BuildFault error;
    decode_rule(&r, v);
    error = build_rule(&r, &issue);
    if (error == BUILD_OK)
        return record(k, RULE_LABEL, v);
    msg = finite_space(k, 512);
    if (error == BUILD_SOURCE) {
        snprintf(msg, 512, "rule %s writes source %s", decl_name(k), issue.loc);
        fault(k, c->at, "OUTPUT_IN_SOURCE", msg, "use an output root");
    }
    if (error == BUILD_UNDECLARED) {
        snprintf(msg, 512, "rule %s writes undeclared %s", decl_name(k), issue.loc);
        fault(k, c->at, "WRITE_UNDECLARED", msg, "declare the write in the output list");
    }
    if (error == BUILD_REPEAT_OUTPUT) {
        snprintf(msg, 512, "rule %s repeats %s", decl_name(k), issue.loc);
        fault(k, c->at, "DUP_OUTPUT", msg, "give the location one producer");
    }
    fault(k, c->at, "BUILD_OUTPUT", "rule needs an output", "declare at least one output");
    return (Judgement){0};
}

static void graph_error(Kernel *k, Position at, BuildFault code, BuildIssue *issue,
                        const char *names[])
{
    char *msg = finite_space(k, 1024);
    if (code == BUILD_DUP_OUTPUT) {
        snprintf(msg, 1024, "rules %s and %s write %s", names[issue->a],
                 names[issue->b], issue->loc);
        fault(k, at, "DUP_OUTPUT", msg, "give the location one producer");
    }
    if (code == BUILD_MISSING) {
        snprintf(msg, 1024, "rule %s needs %s", names[issue->a], issue->loc);
        fault(k, at, "MISSING_INPUT", msg, "include its producer or read a source");
    }
    if (code == BUILD_CYCLE && issue->length) {
        unsigned i;
        char *hint = finite_space(k, 4096);
        const char *start = names[issue->loop[0]];
        size_t used = snprintf(hint, 4096, "break %s", start);
        snprintf(msg, 1024, "cycle at rule %s", start);
        /* At most nine names of 255 bytes and eight paths of 80 bytes. */
        for (i = 1; i <= issue->length; ++i)
            used += snprintf(hint + used, 4096 - used, " -> %s",
                             names[issue->loop[i % issue->length]]);
        for (i = 0; i < issue->length; ++i)
            used += snprintf(hint + used, 4096 - used, "%s%s",
                             i ? ", " : " via ", issue->via[i]);
        fault(k, at, "CYCLE", msg, hint);
    }
    exhausted(k);
}

static void bad_slots(Kernel *k, Position at)
{
    fault(k, at, "BUILD_SLOTS", "invalid rule list",
          "give a cons list of rule references ending in nil");
}

/* Keep the list syntax for slot diagnostics. Check cons and nil in
   the same scope as other prelude names. A slot must name a Rule. */
static int bare(Kernel *k, Scope *s, Term *t, const char *name)
{
    return t->form == ATOM && t->as.atom.kind == NAME && named(t->as.atom.text, name) &&
           !declared(k, s, t->as.atom).code;
}

static const char *slot_name(Kernel *k, Term *t)
{
    Text name = t->spelling.len ? t->spelling : t->as.atom.text;
    char *out = finite_space(k, name.len + 1);
    memcpy(out, name.data, name.len);
    return out;
}

static void graph_label(Kernel *k, BuildGraph *g, Value *v, Schema *type)
{
    Value *list;
    memset(g, 0, sizeof(*g));
    g->capacity = type ? type->inputs[0] : BUILD_SLOTS;
    g->worker_cap = type ? type->inputs[1] : BUILD_SLOTS;
    g->workers = number_of(v->a);
    for (list = v->b; is_op(list, F_CONS); list = list->b) {
        if (g->count >= BUILD_SLOTS)
            exhausted(k);
        spend(k);
        decode_rule(&g->rule[g->count++], list->a);
    }
}

/* Graph labels and kernel cells are immutable until the kernel is
   freed. Reuse a decode only at the same label address. The finite
   arena bounds all entries. A projection can evaluate another graph
   without changing the graph of the outer projection. */
typedef struct DecodedGraph {
    struct DecodedGraph *next;
    Value *label;
    BuildGraph graph;
} DecodedGraph;

static const BuildGraph *related(Kernel *k, Value *v)
{
    DecodedGraph *row;
    BuildIssue issue;
    for (row = k->decoded; row; row = row->next) {
        spend(k);
        if (row->label == v)
            return &row->graph;
    }
    row = finite_space(k, sizeof(*row));
    graph_label(k, &row->graph, v, NULL);
    if (build_graph(&row->graph, &issue) != BUILD_OK)
        exhausted(k);
    row->label = v;
    row->next = k->decoded;
    k->decoded = row;
    return &row->graph;
}

typedef struct SlotNames {
    struct SlotNames *next;
    Value *label;
    const char *name[BUILD_SLOTS];
} SlotNames;

static Judgement graph(Kernel *k, Call *c)
{
    BuildGraph g;
    BuildIssue issue;
    BuildFault code;
    Schema *p = schema_of(c->expected);
    Term *list = c->y;
    unsigned n = 0, i, workers;
    const char *names[BUILD_SLOTS];
    Value *rules[BUILD_SLOTS], *tail, *v;
    char *msg;
    if (!has_sort(p, GRAPH_LABEL))
        mismatch(k, c->at);
    workers = numeral(k, c->x);
    if (!workers || workers > p->inputs[1]) {
        msg = finite_space(k, 512);
        if (workers > CAPACITY_BOUND)
            snprintf(msg, 512, "target %s requests more than %u workers with bound %u",
                     decl_name(k), CAPACITY_BOUND, p->inputs[1]);
        else
            snprintf(msg, 512, "target %s requests %u workers with bound %u",
                     decl_name(k), workers, p->inputs[1]);
        fault(k, c->at, "CAP_EXCEEDED", msg, "use at least one worker within the bound");
    }
    while (!bare(k, c->scope, list, "nil")) {
        Arg *args;
        Term *head;
        Value *rule;
        spend(k);
        if (list->form != APPLY || !bare(k, c->scope, list->as.app.head, "cons"))
            bad_slots(k, list->at);
        args = list->as.app.first;
        if (!args || !args->next || args->next->next)
            bad_slots(k, list->at);
        head = args->term;
        if (head->form != ATOM || (head->as.atom.kind != NAME &&
            head->as.atom.kind != HASH && head->as.atom.kind != QUALIFIED))
            bad_slots(k, head->at);
        rule = read_sort(k, c->scope, head, RULE_LABEL);
        if (n == p->inputs[0]) {
            msg = finite_space(k, 512);
            snprintf(msg, 512, "rule %s at %s exceeds %u slots", slot_name(k, head),
                     bytes_of(rule->b->a) + 1, n);
            fault(k, c->at, "CAP_EXCEEDED", msg, "increase the graph bound or remove a slot");
        }
        names[n] = slot_name(k, head);
        rules[n++] = rule;
        list = args->next->term;
    }
    tail = node_value(k, F_NIL, NULL, NULL, NULL);
    for (i = n; i; --i)
        tail = node_value(k, F_CONS, rules[i-1], tail, NULL);
    v = packed(k, number_value(k, workers), tail);
    graph_label(k, &g, v, p);
    code = build_graph(&g, &issue);
    if (code != BUILD_OK)
        graph_error(k, c->at, code, &issue, names);
    if (k->file->plan) {
        SlotNames *row = finite_space(k, sizeof(*row));
        row->next = k->file->plan->names;
        k->file->plan->names = row;
        row->label = v;
        for (i = 0; i < n; ++i)
            row->name[i] = names[i];
    }
    return known(k, v, c->expected);
}

unsigned circuit_rows(Kernel *k, Item *item, Global *g)
{
    BuildGraph graph;
    AirShape shape;
    AirError e;
    if (!closed(k, g->value))
        fault(k, item->start.at, "BUILD_OPEN", "open build label",
              "supply closed values to a build constructor");
    graph_label(k, &graph, g->value, schema_of(g->type));
    e = air_count(&graph, &shape);
    if (e == AIR_SOURCES)
        fault(k, item->start.at, "AIR_SOURCES", "more than 8 source locations",
              "reduce the source set for this proof");
    if (e == AIR_LIMIT)
        fault(k, item->start.at, "AIR_LIMIT", "circuit exceeds 2048 rows",
              "use a smaller graph for this proof");
    if (e != AIR_OK)
        exhausted(k);
    return shape.m;
}

void capture_target(Kernel *k, Item *item, Global *g)
{
    PlanRequest *request = k->file->plan;
    SlotNames *row;
    BuildIssue issue;
    unsigned i;
    if (!named(item->name, request->target))
        return;
    if (!closed(k, g->value))
        fault(k, item->start.at, "BUILD_OPEN", "open build label",
              "supply closed values to a build constructor");
    graph_label(k, &request->graph, g->value, schema_of(g->type));
    if (build_graph(&request->graph, &issue) != BUILD_OK ||
        !build_plan(&request->graph, &request->steps))
        exhausted(k);
    for (row = request->names; row && row->label != g->value; row = row->next)
        spend(k);
    for (i = 0; i < request->graph.count; ++i) {
        if (row)
            strcpy(request->name[i], row->name[i]);
        else
            snprintf(request->name[i], MAX_NAME + 1, "slot%u", i);
    }
    request->found = 1;
}

static void schedule_fault(Kernel *k, Position at, BuildFault f, BuildIssue *issue)
{
    char *msg = finite_space(k, 128);
    unsigned t = issue->a, key = issue->b;
    if (f == BUILD_EARLY) {
        snprintf(msg, 128, "event %u starts key %u before its producers finish", t, key);
        fault(k, at, "SCHEDULE", msg, "finish each producer first");
    }
    if (f == BUILD_BUSY) {
        snprintf(msg, 128, "event %u exceeds the worker count", t);
        fault(k, at, "SCHEDULE", msg, "finish an active action first");
    }
    if (f == BUILD_REPEAT) {
        snprintf(msg, 128, "event %u repeats key %u", t, key);
        fault(k, at, "SCHEDULE", msg, "start a key only once");
    }
    if (f == BUILD_INACTIVE) {
        snprintf(msg, 128, "event %u finishes inactive key %u", t, key);
        fault(k, at, "SCHEDULE", msg, "finish only an active action");
    }
    if (f == BUILD_INCOMPLETE)
        fault(k, at, "SCHEDULE", "incomplete schedule", "finish every distinct action");
    snprintf(msg, 128, "invalid event %u", t);
    fault(k, at, "SCHEDULE", msg, "give +i or -i for a representative slot");
}

static Judgement schedule(Kernel *k, Call *c)
{
    Judgement j = infer(k, c->scope, c->x);
    Schema *p = schema_of(j.type);
    Value *v;
    const BuildGraph *g;
    BuildRun run;
    BuildIssue issue;
    BuildFault f;
    char text[4 * BUILD_SLOTS + 1];
    if (!has_sort(p, GRAPH_LABEL))
        mismatch(k, c->x->at);
    v = eval(k, j.code, environment(c->scope));
    if (!closed(k, v))
        fault(k, c->x->at, "BUILD_OPEN", "open build label",
              "supply closed values to a build constructor");
    g = related(k, v);
    if (!string_arg(k, c->y, text, sizeof(text) - 1))
        fault(k, c->at, "SCHEDULE", "invalid event word", "give at most 16 start or finish events");
    f = build_schedule(g, text, &run, &issue);
    if (f != BUILD_OK)
        schedule_fault(k, c->at, f, &issue);
    p = build_schema(k, RUN_LABEL, p->inputs[0], p->inputs[1], NULL);
    return known(k, packed(k, v, label(k, text)), quotient(k, p));
}

static Judgement observe_build(Kernel *k, Builder fn, Call *c)
{
    Judgement x = infer(k, c->scope, c->x);
    Schema *p = schema_of(x.type), *result;
    unsigned n;
    Code *key = NULL;
    if (!has_sort(p, fn == O_EVENTS ? RUN_LABEL : GRAPH_LABEL))
        mismatch(k, c->x->at);
    n = p->inputs[0];
    if (fn == O_EVENTS) {
        const BuildGraph *g;
        unsigned i;
        Value *v = eval(k, x.code, environment(c->scope));
        if (!closed(k, v))
            fault(k, c->x->at, "BUILD_OPEN", "open build label",
                  "supply closed values to a build constructor");
        g = related(k, v->a);
        result = make_schema(k, TRACES, NULL, NULL, n);
        for (i = 0; i < n; ++i)
            result->inputs[i] = g->needs[i];
        return (Judgement){operation(k, F_EVENTS, x.code, NULL, NULL), quotient(k, result)};
    }
    result = make_schema(k, RULES, NULL, NULL, n);
    if (fn == O_DEPS)
        key = check(k, c->scope, c->y, quotient(k, index_schema(k, natural(k, n))));
    return (Judgement){operation(k, key ? F_DEPS : F_ACTIONS, x.code, key, NULL),
                       quotient(k, result)};
}

/* An Act label is one cell with a finite response alphabet. Store the
   response description, not just its class count. Keep both bytes of
   each stream cap in a ProcResult. */
static Schema *effect_type(Kernel *k, Schema *response)
{
    Schema *p = simple(k, ACT_LABEL);
    p->a = response;
    return p;
}

static Schema *blob_type(Kernel *k, unsigned n)
{
    return make_schema(k, WORDS, index_schema(k, natural(k, 256)), NULL, n);
}

static Schema *proc_type(Kernel *k, unsigned out, unsigned err)
{
    Schema *p = simple(k, PROC_LABEL);
    Schema *streams = make_schema(k, PRODUCT, blob_type(k, out), blob_type(k, err), 0);
    Schema *exit_pair = make_schema(k, PRODUCT, simple(k, EXIT_LABEL), streams, 0);
    Schema *signal_pair = make_schema(k, PRODUCT, simple(k, SIGNAL_LABEL), streams, 0);
    Schema *tail = make_schema(k, OPTIONAL, streams, NULL, 0);
    tail = make_schema(k, TAGGED, simple(k, FS_LABEL), tail, 0);
    tail = make_schema(k, TAGGED, signal_pair, tail, 0);
    p->a = make_schema(k, TAGGED, exit_pair, tail, 0);
    p->count = p->a->count;
    p->inputs[0] = out & 255;
    p->inputs[1] = out >> 8;
    p->inputs[2] = err & 255;
    p->inputs[3] = err >> 8;
    return p;
}

static Schema *response_type(Kernel *k, int capped, Schema *error, Schema *value)
{
    if (capped)
        value = make_schema(k, OPTIONAL, value, NULL, 0);
    return make_schema(k, TAGGED, error, value, 0);
}

static void permit(Kernel *k, Call *c, BuildRule *r, ActKind op, Value *where)
{
    Location loc = decode_location(where);
    if (!build_permits(r, op, &loc)) {
        char *msg = finite_space(k, 512);
        int writes = op == ACT_WRITE || op == ACT_REMOVE;
        snprintf(msg, 512, "item %s %s undeclared %s", decl_name(k),
                 writes ? "writes" : "reads", loc.path);
        if (writes)
            fault(k, c->at, "WRITE_UNDECLARED", msg, "use an output of the selected rule");
        fault(k, c->at, "READ_UNDECLARED", msg, "use an input of the selected rule");
    }
}

static Judgement request_cell(Kernel *k, Builder fn, Call *c)
{
    BuildRule rule;
    ActKind op = (ActKind)(fn - E_READ);
    Value *r = read_sort(k, c->scope, c->x, RULE_LABEL);
    Value *loc = label(k, ""), *operand = number_value(k, 0), *cell;
    Schema *answer;
    decode_rule(&rule, r);
    if (op == ACT_SPAWN) {
        answer = proc_type(k, rule.cmd.stdout_cap, rule.cmd.stderr_cap);
    } else {
        Schema *value;
        loc = read_loc(k, c->scope, c->y);
        permit(k, c, &rule, op, loc);
        if (op == ACT_READ || op == ACT_LIST) {
            unsigned n = numeral(k, c->z);
            if (op == ACT_LIST && n > ACT_NAMES)
                fault(k, c->at, "CAP_EXCEEDED", "invalid list cap", "use 0 to 255 names");
            if (n > ACT_BYTES)
                fault(k, c->at, "CAP_EXCEEDED", "invalid read cap", "use 0 to 65535 bytes");
            operand = number_value(k, n);
            value = op == ACT_READ ? blob_type(k, n) :
                    make_schema(k, WORDS, simple(k, NAME_LABEL), NULL, n);
        } else if (op == ACT_DIGEST) {
            value = simple(k, DIGEST_LABEL);
        } else {
            if (op == ACT_WRITE)
                operand = read_label(k, c->scope, c->z, quotient(k, blob_type(k, ACT_BYTES)));
            value = make_schema(k, SINGLE, NULL, NULL, 0);
        }
        answer = response_type(k, op <= ACT_LIST, simple(k, FS_LABEL), value);
    }
    cell = packed(k, number_value(k, op), packed(k, r, packed(k, loc, operand)));
    return known(k, cell, quotient(k, effect_type(k, answer)));
}

/* The arm is determined by the payload. Only a constructor can pair
   them. The redundant tag never multiplies the quotient count. */
static Judgement response(Kernel *k, Builder fn, Call *c)
{
    Scope *s = c->scope;
    Schema *p = schema_of(c->expected);
    Code *body, *tag, *both = NULL;
    unsigned i, arm = fn - C_PROC_EXIT;
    if (!has_sort(p, PROC_LABEL))
        mismatch(k, c->at);
    if (fn == C_PROC_EXIT || fn == C_PROC_SIGNAL || fn == C_PROC_TIMEOUT) {
        Schema *streams = p->a->a->b;
        Code *out = check(k, s, fn == C_PROC_TIMEOUT ? c->x : c->y, quotient(k, streams->a));
        Code *err = check(k, s, fn == C_PROC_TIMEOUT ? c->y : c->z, quotient(k, streams->b));
        both = operation(k, F_PAIR, out, err, NULL);
    }
    if (fn == C_PROC_EXIT || fn == C_PROC_SIGNAL) {
        Sort sort = fn == C_PROC_EXIT ? EXIT_LABEL : SIGNAL_LABEL;
        Code *detail = check(k, s, c->x, quotient(k, simple(k, sort)));
        body = operation(k, F_PAIR, detail, both, NULL);
    } else if (fn == C_PROC_FAULT) {
        body = check(k, s, c->x, quotient(k, simple(k, FS_LABEL)));
    } else {
        body = operation(k, fn == C_PROC_TIMEOUT ? F_SOME : F_NONE, both, NULL, NULL);
    }
    if (arm < 3)
        body = operation(k, F_LEFT, body, NULL, NULL);
    for (i = 0; i < arm && i < 3; ++i)
        body = operation(k, F_RIGHT, body, NULL, NULL);
    tag = constant(k, number_value(k, arm));
    return (Judgement){operation(k, F_PAIR, tag, body, NULL), c->expected};
}

static Judgement result_term(Kernel *k, Builder fn, Call *c)
{
    if (fn <= T_ARM) {
        Sort sort = fn == T_EXIT ? EXIT_LABEL : fn == T_SIGNAL ? SIGNAL_LABEL : ARM_LABEL;
        return as_type(k, simple(k, sort));
    }
    if (fn == C_EXIT_CODE || fn == C_SIGNAL_NO) {
        unsigned n = numeral(k, c->x);
        if (fn == C_EXIT_CODE && n > 255)
            fault(k, c->at, "CAP_EXCEEDED", "invalid exit code", "use 0 to 255");
        if (fn == C_SIGNAL_NO && (!n || n > 255))
            fault(k, c->at, "CAP_EXCEEDED", "invalid signal number", "use 1 to 255");
        return record(k, fn == C_EXIT_CODE ? EXIT_LABEL : SIGNAL_LABEL, number_value(k, n));
    }
    if (fn <= C_OUTSIDE)
        return record(k, FS_LABEL, number_value(k, fn - C_NOT_FOUND));
    if (fn <= C_OUTPUT_OVER)
        return record(k, ARM_LABEL, number_value(k, fn - C_EXITED));
    if (fn <= C_PROC_OVER)
        return response(k, fn, c);
    {
        Judgement j = infer(k, c->scope, c->x);
        Schema *p = schema_of(j.type);
        int arm = fn == O_PROC_ARM;
        if (!has_sort(p, PROC_LABEL))
            mismatch(k, c->at);
        return (Judgement){operation(k, arm ? F_FIRST : F_SECOND, j.code, NULL, NULL),
                           quotient(k, arm ? simple(k, ARM_LABEL) : p->a)};
    }
}

static Judgement effect_term(Kernel *k, Builder fn, Call *c)
{
    Scope *s = c->scope;
    if (fn >= T_EXIT)
        return result_term(k, fn, c);
    if (fn == T_KEY)
        return as_type(k, simple(k, KEY_LABEL));
    if (fn == C_KEY) {
        Code *d = check(k, s, c->x, quotient(k, simple(k, DIGEST_LABEL)));
        return (Judgement){d, quotient(k, simple(k, KEY_LABEL))};
    }
    if (fn == O_IS_SOME) {
        Judgement p = infer(k, s, c->x);
        Schema *t = schema_of(p.type);
        if (!t || t->shape != OPTIONAL)
            mismatch(k, c->x->at);
        return (Judgement){operation(k, F_IS_SOME, p.code, NULL, NULL),
                           quotient(k, make_schema(k, LOGICAL, NULL, NULL, 0))};
    }
    if (fn == T_FS || fn == T_NAME)
        return as_type(k, simple(k, fn == T_FS ? FS_LABEL : NAME_LABEL));
    if (fn == T_PROC) {
        unsigned out = numeral(k, c->x), err = numeral(k, c->y);
        if (out > ACT_BYTES || err > ACT_BYTES)
            fault(k, c->at, "CAP_EXCEEDED", "invalid stream cap",
                  "use 0 to 65535 bytes per stream");
        return as_type(k, proc_type(k, out, err));
    }
    if (fn == T_ACT)
        return as_type(k, effect_type(k, alphabet(k, s, c->x)));
    if (fn == T_CAPPED || fn == T_RESULT) {
        Schema *error = alphabet(k, s, c->x);
        Schema *value = alphabet(k, s, c->y);
        return as_type(k, response_type(k, fn == T_CAPPED, error, value));
    }
    return request_cell(k, fn, c);
}

void capture_effect(Kernel *k, Item *item, Global *g)
{
    PlanRequest *request = k->file->plan;
    BuildAct *effect = request->effect;
    Value *cell = g->value, *data;
    if (!named(item->name, request->target) || !has_sort(schema_of(g->type), ACT_LABEL))
        return;
    if (!closed(k, cell))
        fault(k, item->start.at, "BUILD_OPEN", "open build label",
              "supply closed values to a build constructor");
    effect->kind = number_of(cell->a);
    decode_rule(&effect->rule, cell->b->a);
    if (effect->kind != ACT_SPAWN)
        effect->loc = decode_location(cell->b->b->a);
    data = cell->b->b->b;
    effect->count = 0;
    if (effect->kind == ACT_WRITE) {
        while (is_op(data, F_CONS)) {
            spend(k);
            if (effect->count == ACT_BYTES)
                exhausted(k);
            effect->bytes[effect->count++] = number_of(data->a);
            data = data->b;
        }
    } else {
        effect->count = number_of(data);
    }
    request->found = 1;
}

static Judgement point(Kernel *k, Builder fn, Call *c);
static Judgement view(Kernel *k, Builder fn, Call *c);

Judgement build_term(Kernel *k, Scope *s, Term *t, Value *expected)
{
    Term *head = t->form == APPLY ? t->as.app.head : t;
    const Entry *e = entry(head->as.atom.text);
    Arg *arg = t->form == APPLY ? t->as.app.first : NULL;
    Call c = {s, t->at, expected, NULL, NULL, NULL};
    Term **a[] = {&c.x, &c.y, &c.z};
    unsigned i = 0;
    if (!e)
        exhausted(k);
    while (arg && i < e->n) {
        *a[i++] = arg->term;
        arg = arg->next;
    }
    if (arg || i != e->n)
        fault(k, t->at, "FINITE_ARGS", "wrong number of arguments",
              "give all arguments of the finite operation");
    if (e->fn <= T_OCCUPANT)
        return build_type(k, e->fn, &c);
    if (e->fn <= C_COMMAND || e->fn == C_DISCOVER)
        return basic(k, e->fn, &c);
    if (e->fn == C_ACTION) {
        Position outer = k->action_at;
        Judgement result;
        k->action_at = c.at;
        result = action(k, &c);
        k->action_at = outer;
        return result;
    }
    if (e->fn == C_GRAPH)
        return graph(k, &c);
    if (e->fn == C_SCHEDULE)
        return schedule(k, &c);
    if (e->fn <= O_EVENTS)
        return observe_build(k, e->fn, &c);
    if (e->fn <= C_OCCUPANT)
        return point(k, e->fn, &c);
    if (e->fn <= O_WORKER_CUT)
        return view(k, e->fn, &c);
    return effect_term(k, e->fn, &c);
}

static Value *key_set(Kernel *k, unsigned mask)
{
    Value *v = node_value(k, F_EMPTY, NULL, NULL, NULL);
    unsigned i;
    for (i = 0; i < BUILD_SLOTS; ++i) {
        if (mask & (1u << i)) {
            Value *one = node_value(k, F_SINGLETON, number_value(k, i), NULL, NULL);
            v = reduce_finite(k, F_UNION, one, v, NULL);
        }
    }
    return v;
}

static Value *project_build(Kernel *k, Operation op, Value *a, Value *b, Value *c);

Value *build_reduce(Kernel *k, Operation op, Value *a, Value *b, Value *c)
{
    const BuildGraph *g;
    if (op == F_IS_SOME) {
        if (is_op(a, F_NONE) || is_op(a, F_SOME))
            return number_value(k, is_op(a, F_SOME));
        return NULL;
    }
    if (op == F_LOC_PRESENTATION || op == F_LOC_VALUE) {
        char path[BUILD_PATH + 2];
        if (!is_literal(a, L_LABEL))
            return NULL;
        if (op == F_LOC_PRESENTATION)
            return presentation(k, build_schema(k, LOC_LABEL, 0, 0, a->literal->label));
        /* One role byte, the root, slash, normalized path and zero. */
        snprintf(path, sizeof(path), "%s/%s", bytes_of(a), bytes_of(b));
        return label(k, path);
    }
    if (op > F_EVENTS)
        return project_build(k, op, a, b, c);
    if (op == F_DEPS && (!is_op(a, F_PAIR) || !is_literal(b, L_NUMBER))) {
        Value *cut = node_value(k, F_RANK_CUT, a, b, NULL);
        return node_value(k, F_FIRST, cut, NULL, NULL);
    }
    if (!is_op(a, F_PAIR))
        return NULL;
    if (op == F_EVENTS) {
        BuildRun run;
        BuildIssue issue;
        Value *v;
        g = related(k, a->a);
        if (build_schedule(g, bytes_of(a->b), &run, &issue) != BUILD_OK)
            exhausted(k);
        v = literal(k, L_SUMMARY);
        v->literal->summary = finite_space(k, sizeof(Summary));
        *v->literal->summary = run.trace;
        return v;
    }
    g = related(k, a);
    if (op == F_ACTIONS)
        return key_set(k, g->keys);
    if (op == F_DEPS && is_literal(b, L_NUMBER))
        return key_set(k, g->needs[number_of(b)]);
    return NULL;
}

static void keys(unsigned mask)
{
    unsigned i, n = 0;
    putchar('[');
    for (i = 0; i < BUILD_SLOTS; ++i)
        if (mask & (1u << i))
            printf("%s%u", n++ ? "," : "", i);
    putchar(']');
}

/* These fields contain only names, full pins and checked paths. In
   particular, a literal command argument is never emitted as JSON. */
void print_plan(const PlanRequest *request)
{
    const BuildGraph *g = &request->graph;
    unsigned i, n = 0;
    printf("{\"schema\":\"kiln-plan-v1\",\"target\":\"%s\","
           "\"capacity\":{\"rules\":%u,\"workers\":%u},\"workers\":%u,\"slots\":[",
           request->target, g->capacity, g->worker_cap, g->workers);
    for (i = 0; i < g->count; ++i)
        printf("%s[\"%s\",%u]", i ? "," : "", request->name[i], g->key[i]);
    fputs("],\"actions\":[", stdout);
    for (i = 0; i < g->count; ++i) {
        const BuildRule *r = &g->rule[i];
        unsigned j, reads = 0;
        if (!(g->keys & (1u << i)))
            continue;
        printf("%s{\"key\":%u,\"rank\":%u,\"tool\":\"%s\",\"inputs\":[",
               n++ ? "," : "", i, g->rank[i], r->cmd.tool.path);
        for (j = 0; j < r->cmd.argc; ++j)
            if (build_read(r->cmd.args[j].kind))
                printf("%s\"%s\"", reads++ ? "," : "", r->cmd.args[j].loc.path);
        fputs("],\"outputs\":[", stdout);
        for (j = 0; j < r->count; ++j)
            printf("%s\"%s\"", j ? "," : "", r->outputs[j].path);
        fputs("],\"needs\":", stdout);
        keys(g->needs[i]);
        putchar('}');
    }
    fputs("],\"batches\":[", stdout);
    for (i = 0; i < request->steps.count; ++i) {
        if (i)
            putchar(',');
        keys(request->steps.batch[i]);
    }
    puts("]}");
}

/* A point is a graph or run together with a selected occurrence.
   Pick a member of the actual domain, including for an empty graph.
   The sort keeps the two capacity bounds, the label keeps the base. */
static int read_in(const BuildGraph *g, const Location *loc)
{
    unsigned i, j;
    for (i = 0; i < g->count; ++i) {
        const BuildCmd *cmd = &g->rule[i].cmd;
        for (j = 0; j < cmd->argc; ++j)
            if (build_read(cmd->args[j].kind) &&
                same_location(&cmd->args[j].loc, loc))
                return 1;
    }
    return 0;
}

/* A cut counts the events consumed. Starts and finishes count from 0. */
static int running(const BuildRun *run, unsigned i, unsigned cut)
{
    return run->start[i] < cut && cut <= run->finish[i];
}

static Judgement point(Kernel *k, Builder fn, Call *c)
{
    Scope *s = c->scope;
    Judgement j;
    Schema *p;
    Value *base, *index;
    Sort sort;
    const BuildGraph *g;
    int run = fn == C_LAUNCH || fn == C_DELIVERY;
    if (fn == C_INPUT || fn == C_SOURCE) {
        Value *loc = read_loc(k, s, c->x);
        if (fn == C_SOURCE && *bytes_of(loc) != 's')
            fault(k, c->at, "BUILD_POINT", "expected a source", "select a source location");
        return record(k, fn == C_SOURCE ? SOURCE_LABEL : INPUT_LABEL, loc);
    }
    j = infer(k, s, c->x);
    p = schema_of(j.type);
    if (!has_sort(p, fn == C_OCCUPANT ? LAUNCH_LABEL : run ? RUN_LABEL : GRAPH_LABEL))
        mismatch(k, c->x->at);
    base = eval(k, j.code, environment(s));
    if (!closed(k, base))
        fault(k, c->x->at, "BUILD_OPEN", "open build label",
              "supply closed values to a build constructor");
    if (fn == C_OCCUPANT) {
        BuildRun timeline;
        BuildIssue issue;
        Schema *cut = index_schema(k, natural(k, 2 * p->inputs[0] + 1));
        index = read_label(k, s, c->y, quotient(k, cut));
        g = related(k, base->a->a);
        if (build_schedule(g, bytes_of(base->a->b), &timeline, &issue) != BUILD_OK)
            exhausted(k);
        if (!running(&timeline, number_of(base->b), number_of(index)))
            fault(k, c->at, "BUILD_POINT", "key is not running",
                  "select a cut after its start and before its finish");
        p = build_schema(k, OCCUPANT_LABEL, p->inputs[0], p->inputs[1], NULL);
        return known(k, packed(k, base, index), quotient(k, p));
    }
    g = related(k, run ? base->a : base);
    if (fn == C_LAUNCH) {
        index = read_label(k, s, c->y, quotient(k, index_schema(k, natural(k, p->inputs[0]))));
        if (!(g->keys & (1u << number_of(index))))
            fault(k, c->at, "BUILD_POINT", "key has no start", "select a representative action");
        sort = LAUNCH_LABEL;
    } else {
        Location loc;
        index = read_loc(k, s, c->y);
        loc = decode_location(index);
        if (fn == C_INLET) {
            if (!read_in(g, &loc))
                fault(k, c->at, "BUILD_POINT", "location is not an input", "select a declared read");
            sort = INLET_LABEL;
        } else {
            if (build_owner(g, &loc, NULL) < 0)
                fault(k, c->at, "BUILD_POINT", "location is not an output", "select a declared output");
            sort = run ? DELIVERY_LABEL : OUTLET_LABEL;
        }
    }
    p = build_schema(k, sort, p->inputs[0], p->inputs[1], NULL);
    return known(k, packed(k, base, index), quotient(k, p));
}

static Schema *product_schema(Kernel *k, Schema *a, Schema *b)
{
    return make_schema(k, PRODUCT, a, b, 0);
}

static Schema *map_cut(Kernel *k, Schema *a, Schema *b)
{
    Schema *entry = product_schema(k, a, b);
    Schema *rest = make_schema(k, MAPPING, a, b, 0);
    return product_schema(k, entry, rest);
}

static Code *arrow(Kernel *k, Schema *domain, Code *range)
{
    return binder_code(k, K_PI, ++k->fresh, constant(k, quotient(k, domain)), range);
}

/* These are Pi types, not executable host callbacks. The answer
   function can see just the command, input vector and selected output. */
static Judgement outcome_view(Kernel *k, Builder fn, Call *c, Code *base)
{
    Schema *digest = simple(k, DIGEST_LABEL);
    Schema *output = simple(k, OUTPUT_LABEL);
    Schema *vector = make_schema(k, WORDS, digest, NULL, BUILD_ARGS);
    Code *d = constant(k, quotient(k, digest));
    Code *source = arrow(k, simple(k, SOURCE_LABEL), d);
    Code *fn_type = arrow(k, simple(k, CMD_LABEL), arrow(k, vector, arrow(k, output, d)));
    Code *src = check(k, c->scope, c->y, eval(k, source, NULL));
    Code *f = check(k, c->scope, c->z, eval(k, fn_type, NULL));
    Operation op = fn == O_READ_VALUES ? F_READ_VALUES :
                   fn == O_OTHER_WRITES ? F_OTHER_WRITES : F_FINISH_STORE;
    Schema *result = fn == O_READ_VALUES ? vector : make_schema(k, MAPPING, output, digest, 0);
    return (Judgement){operation(k, op, base, src, f), quotient(k, result)};
}

static Code *unary(Kernel *k, Operation op, Code *x)
{
    return operation(k, op, x, NULL, NULL);
}

static Code *launch_key(Kernel *k, Code *x)
{
    return unary(k, F_FIRST, unary(k, F_FIRST, unary(k, F_START_CUT, x)));
}

static Judgement view(Kernel *k, Builder fn, Call *c)
{
    Judgement j = infer(k, c->scope, c->x);
    Schema *p = schema_of(j.type), *type = NULL, *key, *set;
    unsigned n, w;
    Code *x = j.code, *z = NULL;
    Sort arg = LAUNCH_LABEL;
    if (fn == O_RANK_CUT)
        arg = GRAPH_LABEL;
    if (fn == O_OWNER_CUT || fn == O_COMMAND_OF || fn == O_READ_VALUES)
        arg = OUTLET_LABEL;
    if (fn == O_ORIGIN_CUT)
        arg = INLET_LABEL;
    if (fn == O_GRAPH_OF || fn == O_LANE_CUT || fn == O_FINISH_STORE)
        arg = RUN_LABEL;
    if (fn == O_SITE || fn == O_OTHER_WRITES)
        arg = DELIVERY_LABEL;
    if (fn == O_WORKER_CUT)
        arg = OCCUPANT_LABEL;
    if (!has_sort(p, arg))
        mismatch(k, c->x->at);
    n = p->inputs[0];
    w = p->inputs[1];
    key = index_schema(k, natural(k, n));
    if (fn == O_RANK_CUT || fn == O_LANE_CUT) {
        int lanes = fn == O_LANE_CUT;
        Schema *at = lanes ? index_schema(k, natural(k, 2 * n + 1)) : key;
        Code *index = check(k, c->scope, c->y, quotient(k, at));
        set = make_schema(k, RULES, NULL, NULL, lanes ? w : n);
        type = product_schema(k, set, set);
        z = operation(k, lanes ? F_LANE_CUT : F_RANK_CUT, x, index, NULL);
    } else if (fn == O_OWNER_CUT) {
        type = map_cut(k, simple(k, OUTPUT_LABEL), key);
        z = unary(k, F_OWNER_CUT, x);
    } else if (fn == O_ORIGIN_CUT) {
        Schema *producer = product_schema(k, simple(k, OUTPUT_LABEL), key);
        Schema *origin = make_schema(k, TAGGED, simple(k, SOURCE_LABEL), producer, 0);
        type = map_cut(k, simple(k, INPUT_LABEL), origin);
        z = unary(k, F_ORIGIN_CUT, x);
    } else if (fn == O_WORKER_CUT) {
        type = map_cut(k, index_schema(k, natural(k, w)), key);
        z = unary(k, F_WORKER_CUT, x);
    } else if (fn == O_START_CUT) {
        type = map_cut(k, key, index_schema(k, natural(k, 2 * n)));
        z = unary(k, F_START_CUT, x);
    } else if (fn == O_GRAPH_OF) {
        type = build_schema(k, GRAPH_LABEL, n, w, NULL);
        z = unary(k, F_GRAPH_OF, x);
    } else if (fn == O_RUN_OF) {
        type = build_schema(k, RUN_LABEL, n, w, NULL);
        z = unary(k, F_RUN_OF, x);
    } else if (fn == O_KEY_OF) {
        type = key;
        z = launch_key(k, x);
    } else if (fn == O_FINISH_CUT) {
        /* A valid start partitions the earlier finishes into all
           required producers and the other completed actions. */
        Code *base = unary(k, F_GRAPH_OF, unary(k, F_RUN_OF, x));
        Code *required = operation(k, F_DEPS, base, launch_key(k, x), NULL);
        set = make_schema(k, RULES, NULL, NULL, n);
        type = product_schema(k, set, set);
        z = operation(k, F_PAIR, required, unary(k, F_DONE_REST, x), NULL);
    } else if (fn == O_SITE) {
        type = build_schema(k, OUTLET_LABEL, n, w, NULL);
        z = unary(k, F_SITE, x);
    } else if (fn == O_COMMAND_OF) {
        type = simple(k, CMD_LABEL);
        z = unary(k, F_COMMAND_OF, x);
    } else if (fn == O_READ_VALUES || fn == O_OTHER_WRITES || fn == O_FINISH_STORE) {
        return outcome_view(k, fn, c, x);
    } else {
        exhausted(k);
    }
    return (Judgement){z, quotient(k, type)};
}

static Value *rule_at(Value *graph, unsigned i)
{
    Value *xs = graph->b;
    while (i--)
        xs = xs->b;
    return xs->a;
}

static Value *binding_cut(Kernel *k, Operation op, const BuildGraph *g, Value *graph, Value *at)
{
    Value *rest = node_value(k, F_BLANK, NULL, NULL, NULL), *item = NULL;
    unsigned i;
    for (i = 0; i < g->count; ++i) {
        Value *rule, *list;
        if (i != g->key[i])
            continue;
        rule = rule_at(graph, i);
        list = op == F_OWNER_CUT ? rule->b : rule->a->b->b;
        for (; is_op(list, F_CONS); list = list->b) {
            Value *loc, *v;
            spend(k);
            if (op == F_OWNER_CUT) {
                loc = list->a;
                v = number_value(k, i);
            } else {
                Location where;
                if (!build_read(number_of(list->a->a)))
                    continue;
                loc = list->a->b;
                where = decode_location(loc);
                if (where.source) {
                    v = node_value(k, F_LEFT, loc, NULL, NULL);
                } else {
                    int owner = build_owner(g, &where, NULL);
                    if (owner < 0)
                        exhausted(k);
                    v = packed(k, loc, number_value(k, (unsigned)owner));
                    v = node_value(k, F_RIGHT, v, NULL, NULL);
                }
            }
            if (equal(k, loc, at))
                item = v;
            else
                rest = reduce_finite(k, F_PUT, loc, v, rest);
        }
    }
    if (!item)
        exhausted(k);
    return packed(k, packed(k, at, item), rest);
}

static Value *start_cut(Kernel *k, const BuildGraph *g, BuildRun *run, Value *key)
{
    Value *rest = node_value(k, F_BLANK, NULL, NULL, NULL);
    unsigned i, slot = number_of(key);
    for (i = 0; i < g->count; ++i)
        if (i != slot && g->key[i] == i)
            rest = reduce_finite(k, F_PUT, number_value(k, i),
                                 number_value(k, run->start[i]), rest);
    return packed(k, packed(k, key, number_value(k, run->start[slot])), rest);
}

static Value *input_values(Kernel *k, Value *cmd, Value *src, Value *outputs)
{
    Value *vector[BUILD_ARGS], *list, *args = cmd->b->b;
    unsigned n = 0;
    for (; is_op(args, F_CONS); args = args->b) {
        Value *arg = args->a, *loc = arg->b;
        spend(k);
        if (!build_read(number_of(arg->a)))
            continue;
        if (*bytes_of(loc) == 's') {
            vector[n++] = apply(k, src, loc);
        } else {
            Value *prior = reduce_finite(k, F_GET, loc, outputs, NULL);
            if (!is_op(prior, F_SOME))
                exhausted(k);
            vector[n++] = prior->a;
        }
    }
    list = node_value(k, F_NIL, NULL, NULL, NULL);
    while (n)
        list = node_value(k, F_CONS, vector[--n], list, NULL);
    return list;
}

/* For an outlet, compute the producer's ordered inputs by rank. For
   a delivery, replay in finish order, keeping all other publications.
   Use the complete private map for reads even if a downstream action
   needs the selected output. Functions may still be neutral here. */
static Value *publications(Kernel *k, const BuildGraph *g, Value *graph, BuildRun *run,
                           Value *at, Value *src, Value *f)
{
    Value *outputs = node_value(k, F_BLANK, NULL, NULL, NULL), *rest = outputs;
    int owner = -1;
    unsigned t, i;
    if (!run) {
        Location loc = decode_location(at);
        owner = build_owner(g, &loc, NULL);
    }
    for (t = 0; t < (run ? 2 * g->count : g->count); ++t) {
        for (i = 0; i < g->count; ++i) {
            Value *r, *inputs, *write, *xs;
            spend(k);
            if (g->key[i] != i || (run ? run->finish[i] : g->rank[i]) != t)
                continue;
            r = rule_at(graph, i);
            inputs = input_values(k, r->a, src, outputs);
            if (!run && i == (unsigned)owner)
                return inputs;
            write = apply(k, apply(k, f, r->a), inputs);
            for (xs = r->b; is_op(xs, F_CONS); xs = xs->b) {
                Value *d = apply(k, write, xs->a);
                outputs = reduce_finite(k, F_PUT, xs->a, d, outputs);
                if (run && at && !equal(k, xs->a, at))
                    rest = reduce_finite(k, F_PUT, xs->a, d, rest);
            }
        }
    }
    if (!run)
        exhausted(k);
    return at ? rest : outputs;
}

static Value *partition(Kernel *k, unsigned chosen, unsigned total)
{
    if (chosen & ~total)
        exhausted(k);
    return packed(k, key_set(k, chosen), key_set(k, total & ~chosen));
}

static Value *project_build(Kernel *k, Operation op, Value *a, Value *b, Value *c)
{
    const BuildGraph *g;
    BuildRun run;
    BuildIssue issue;
    Value *base;
    unsigned i, key;
    if (!is_op(a, F_PAIR))
        return NULL;
    if (op == F_RUN_OF || op == F_GRAPH_OF)
        return a->a;
    if (op == F_SITE)
        return packed(k, a->a->a, a->b);
    if ((op == F_RANK_CUT || op == F_LANE_CUT) && !is_literal(b, L_NUMBER))
        return NULL;
    if (op == F_RANK_CUT) {
        unsigned lower = 0;
        g = related(k, a);
        key = number_of(b);
        for (i = 0; i < g->count; ++i)
            if ((g->keys & (1u << i)) && g->rank[i] < g->rank[key])
                lower |= 1u << i;
        return partition(k, g->needs[key], lower);
    }
    if (op == F_OWNER_CUT || op == F_ORIGIN_CUT || op == F_COMMAND_OF ||
        op == F_READ_VALUES) {
        g = related(k, a->a);
        if (op == F_COMMAND_OF) {
            Location loc = decode_location(a->b);
            int owner = build_owner(g, &loc, NULL);
            if (owner < 0)
                exhausted(k);
            return rule_at(a->a, (unsigned)owner)->a;
        }
        if (op == F_READ_VALUES)
            return publications(k, g, a->a, NULL, a->b, b, c);
        return binding_cut(k, op, g, a->a, a->b);
    }
    base = op == F_LANE_CUT || op == F_FINISH_STORE ? a :
           op == F_WORKER_CUT ? a->a->a : a->a;
    g = related(k, base->a);
    if (build_schedule(g, bytes_of(base->b), &run, &issue) != BUILD_OK)
        exhausted(k);
    if (op == F_LANE_CUT)
        return partition(k, run.busy[number_of(b)], (1u << g->workers) - 1);
    if (op == F_WORKER_CUT) {
        unsigned cut = number_of(a->b);
        Value *rest = node_value(k, F_BLANK, NULL, NULL, NULL);
        key = number_of(a->a->b);
        for (i = 0; i < g->count; ++i) {
            if (i != key && (g->keys & (1u << i)) && running(&run, i, cut))
                rest = reduce_finite(k, F_PUT, number_value(k, run.lane[i]),
                                     number_value(k, i), rest);
        }
        return packed(k, packed(k, number_value(k, run.lane[key]), a->a->b), rest);
    }
    if (op == F_START_CUT)
        return start_cut(k, g, &run, a->b);
    if (op == F_OTHER_WRITES)
        return publications(k, g, base->a, &run, a->b, b, c);
    if (op == F_FINISH_STORE)
        return publications(k, g, base->a, &run, NULL, b, c);
    if (op == F_DONE_REST) {
        key = number_of(a->b);
        return key_set(k, run.done[key] & ~g->needs[key]);
    }
    return NULL;
}
