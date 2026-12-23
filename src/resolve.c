#include "database.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

/* A file sees its own declarations and just the imports in its prefix. */
struct Binding {
    const char *name, *full;
    Use use;
    Binding *next;
};

typedef struct Local Local;
struct Local {
    Text original, canonical;
    Local *outer;
    unsigned depth;
};

typedef struct {
    Session *session;
    Source *source;
    Member *member;
    Use *overrides;
    unsigned count;
} Resolver;

static int matches_name(Text t, const char *name)
{
    return name && t.len == strlen(name) && !memcmp(t.data, name, t.len);
}

static void expose(Session *s, Source *src, Member *m, Position at)
{
    Binding *b;
    for (b = src->scope; b; b = b->next) {
        search_step(s);
        if (!strcmp(b->name, m->name)) {
            if (!b->full)
                ambiguous(s, at);
            if (b->use.live == m || (m->id && b->use.live->id == m->id))
                return;
        }
    }
    b = reserve(s, sizeof(*b));
    b->name = m->name;
    b->full = m->full;
    b->use = (Use){m, m->version, NULL, NULL};
    b->next = src->scope;
    src->scope = b;
}

static Use pinned(Session *s, Token t, int allow_pending)
{
    char hash[HASH_LEN + 1];
    Use ref = {0};
    if (!hash_text(t.text, hash))
        missing(s, t.at);
    ref.version = stored_version(s, hash);
    if (!ref.version) {
        Job *last = s->db ? s->db->last_pending : NULL;
        PendingPin *pin;
        if (!allow_pending || !last)
            missing(s, t.at);
        pin = reserve(s, sizeof(*pin));
        memcpy(pin->hash, hash, sizeof(hash));
        pin->file = s->file;
        pin->name = s->file->current;
        pin->at = t.at;
        pin->through = last;
        if (last->last_pin)
            last->last_pin->next = pin;
        else
            last->pins = pin;
        last->last_pin = ref.pin = pin;
    }
    return ref;
}

static Use reference_use(Resolver *r, Token t)
{
    Session *s = r->session;
    Binding *b, *found = NULL;
    if (t.kind == HASH) {
        if (r->overrides) {
            unsigned i = r->member->count;
            if (i >= r->count)
                invalid_store(s);
            if (r->overrides[i].live)
                return r->overrides[i];
        }
        return pinned(s, t, r->source != NULL);
    }
    for (b = r->source ? r->source->scope : NULL; b; b = b->next) {
        search_step(s);
        if (matches_name(t.text, t.kind == NAME ? b->name : b->full)) {
            if (found)
                ambiguous(s, t.at);
            found = b;
        }
    }
    if (found)
        return found->use;
    if (!r->source && !r->overrides && !finite_name(t.text)) {
        const char *key = key_hash(s, save_text(s, t.text), 0);
        Version *v = stored_version(s, key);
        if (!v)
            invalid_store(s);
        return (Use){NULL, v, NULL, NULL};
    }
    if (t.kind == QUALIFIED)
        missing(s, t.at);
    if (!finite_name(t.text))
        fail_session(s, t.at, "NAME_UNKNOWN", "unknown name",
                     "use a local name or an earlier declaration");
    return (Use){0};
}

/* Only uses of variables bind. Field names, map entries, keys and
   capacities have their own syntax and never go through this table. */
static void resolve_token(Resolver *r, Local *local, Token *t)
{
    Session *s = r->session;
    Use ref;
    char *key;
    if (t->kind != NAME && t->kind != QUALIFIED && t->kind != HASH)
        return;
    for (; local; local = local->outer) {
        search_step(s);
        if (local->original.len == t->text.len &&
            !memcmp(local->original.data, t->text.data, t->text.len)) {
            t->text = local->canonical;
            return;
        }
    }
    ref = reference_use(r, *t);
    if (ref.live && ref.live->failed)
        r->member->failed = 1;
    if (!ref.version && !ref.pin && !(ref.live && ref.live->pending))
        return;
    if (s->edges == EDGE_BOUND)
        limit(s);
    t->link = ++r->member->count;
    key = reserve(s, HASH_LEN + 2);
    key[0] = '#';
    ref.slot = key + 1;
    if (ref.version)
        memcpy(ref.slot, ref.version->hash, HASH_LEN);
    s->uses[s->edges++] = ref;
    t->text = (Text){key, HASH_LEN + 1};
    t->kind = HASH;
}

static void scope_name(Session *s, Local *here, Local *outer, Text *name)
{
    char *number = reserve(s, 16);
    here->outer = outer;
    here->original = *name;
    here->depth = outer ? outer->depth + 1 : 0;
    sprintf(number, "_v%u", here->depth);
    *name = here->canonical = (Text){number, strlen(number)};
}

static void resolve_term(Resolver *r, Local *env, Term *t)
{
    Local local;
    Arg *a;
    Face *face;
    Field *field;
    TableEntry *row;
    if (!t)
        return;
    search_step(r->session);
    switch (t->form) {
    case ATOM:
        t->spelling = t->as.atom.text;
        if (r->overrides && t->as.atom.kind == HASH && r->member->count < r->count) {
            Member *m = r->overrides[r->member->count].live;
            if (m && m->name)
                t->spelling = (Text){m->name, strlen(m->name)};
        }
        resolve_token(r, env, &t->as.atom);
        break;
    case UNIVERSE:
    case FINITE:
    case MONOID_TERM:
        break;
    case APPLY:
        resolve_term(r, env, t->as.app.head);
        for (a = t->as.app.first; a; a = a->next)
            resolve_term(r, env, a->term);
        break;
    case FUNCTION:
    case PI:
    case LAMBDA:
    case LINE_TERM:
        resolve_term(r, env, t->as.binder.domain);
        if (t->form != FUNCTION) {
            scope_name(r->session, &local, env, &t->as.binder.name);
            env = &local;
        }
        resolve_term(r, env, t->as.binder.body);
        break;
    case LET_TERM:
        resolve_term(r, env, t->as.local.type);
        resolve_term(r, env, t->as.local.value);
        scope_name(r->session, &local, env, &t->as.local.name);
        resolve_term(r, &local, t->as.local.body);
        break;
    case SIMPLE_PATH:
    case DEPENDENT_PATH:
        resolve_term(r, env, t->as.path.family);
        resolve_term(r, env, t->as.path.left);
        resolve_term(r, env, t->as.path.right);
        break;
    case AT_TERM:
        resolve_term(r, env, t->as.use.path);
        resolve_term(r, env, t->as.use.index);
        break;
    case TRANSPORT_TERM:
        resolve_term(r, env, t->as.move.family);
        resolve_term(r, env, t->as.move.from);
        resolve_term(r, env, t->as.move.to);
        resolve_term(r, env, t->as.move.value);
        break;
    case HCOMP_TERM:
        resolve_term(r, env, t->as.box.type);
        resolve_term(r, env, t->as.box.base);
        for (face = t->as.box.faces; face; face = face->next) {
            resolve_token(r, env, &face->dimension);
            resolve_term(r, env, face->tube);
        }
        break;
    case MEET_TERM:
    case JOIN_TERM:
        resolve_term(r, env, t->as.interval.left);
        resolve_term(r, env, t->as.interval.right);
        break;
    case QUOTIENT:
    case PRESENT_TERM:
        for (field = t->as.quotient.fields; field; field = field->next)
            resolve_term(r, env, field->type);
        resolve_term(r, env, t->as.quotient.monoid);
        break;
    case PUSH_TERM:
        resolve_term(r, env, t->as.operation.arg);
        resolve_term(r, env, t->as.operation.target);
        break;
    case OBSERVE_TERM:
    case SELECT_TERM:
        resolve_term(r, env, t->as.operation.target);
        for (row = t->as.operation.entries; row; row = row->next)
            resolve_term(r, env, row->arg);
        break;
    }
}

static Version *resolved_version(Session *s, Item *item)
{
    Version *v = reserve(s, sizeof(*v));
    Text type;
    size_t len;
    const char tag[] = "kiln-v1\n";
    const char sort[] = "kiln-type-v1\n";
    size_t n = sizeof(tag) - 1;
    memcpy(s->scratch, tag, n);
    if (!print_resolved(s->file, item, s->scratch + n, &len, &type))
        failed_file(s);
    sha3_256(v->hash, s->scratch, n + len);
    v->text = save_text(s, (Text){s->scratch + n, len});
    v->type = save_text(s, type);
    v->kind = item->start.kind;
    n = sizeof(sort) - 1;
    memcpy(s->scratch, sort, n);
    memcpy(s->scratch + n, v->type, type.len);
    s->scratch[n + type.len] = '\n';
    sha3_256(v->type_hash, s->scratch, n + type.len + 1);
    return v;
}

static void invalid_signature(Session *s)
{
    s->file = s->root;
    store_fault(s, "STORE_SIGNATURE", "invalid signature", "give one Kiln type or a type hash");
}

/* Reuse the type grammar, binder normalization and kernel formation
   judgement. No value or name from the query can enter the store. */
const char *signature_hash(Session *s, const char *argument)
{
    size_t n = strlen(argument);
    char key[HASH_LEN + 1], *source;
    File *f;
    Member m = {0};
    Resolver r = {s, NULL, &m, NULL, 0};
    Kernel *k;
    Global **links;
    unsigned i;
    if (n == HASH_LEN && hash_text((Text){argument, n}, key))
        return save_text(s, (Text){key, HASH_LEN});
    if (!n || n > MAX_BYTES - 13)
        invalid_signature(s);
    begin_session(s);
    source = reserve(s, n + 14);
    sprintf(source, "def _ : %s\n:= _", argument);
    f = reserve(s, sizeof(*f));
    f->source = (Text){source, strlen(source)};
    f->arena = reserve(s, MAX_SLOTS * sizeof(Slot));
    if (!parse(f) || f->parsed != 1 || f->items->start.kind != DEF ||
        f->items->as.decl.body->form != ATOM ||
        f->items->as.decl.body->as.atom.text.data != source + n + 12)
        invalid_signature(s);
    s->file = f;
    resolve_term(&r, NULL, f->items->as.decl.type);
    links = reserve(s, (m.count + 1) * sizeof(*links));
    for (i = 0; i < m.count; ++i)
        links[i] = s->uses[i].version->checked;
    k = s->kernel;
    k->file = f;
    k->links = links;
    k->fuel = ITEM_FUEL;
    k->start = (Position){1, 1};
    if (setjmp(k->stop))
        invalid_signature(s);
    formation(k, NULL, f->items->as.decl.type);
    s->file = s->root;
    return resolved_version(s, f->items)->type_hash;
}

void check_member(Session *s, Member *m, Item *item)
{
    Version *v = resolved_version(s, item);
    Global **links = reserve(s, (m->count + 1) * sizeof(*links));
    unsigned i;
    v->height = 1;
    for (i = 0; i < m->count; ++i) {
        Version *dep = m->uses[i].version;
        links[i] = dep->checked;
        if (!links[i])
            invalid_store(s);
        if (v->height <= dep->height)
            v->height = dep->height + 1;
    }
    if (v->height > GRAPH_DEPTH)
        limit(s);
    if (s->db && s->db->writing) {
        if (!database_member(s, m, item, v, links) && !m->revisiting) {
            if (s->file != s->root && s->db->verb != UPDATE_TEXT)
                failed_file(s);
            blocked_member(s, m, item->start.kind);
        }
        return;
    }
    v->checked = check_resolved(s->kernel, s->file, item, links);
    if (!v->checked)
        failed_file(s);
    m->version = v;
    v->next = s->versions;
    s->versions = v;
}

void revisit(Session *s, Member *m, Item *item, Use *uses, unsigned count)
{
    Resolver r = {s, NULL, m, uses, count};
    m->uses = s->uses + s->edges;
    resolve_term(&r, NULL, item->as.decl.type);
    resolve_term(&r, NULL, item->as.decl.body);
    if (m->count != count)
        invalid_store(s);
    check_member(s, m, item);
}

static void declare_member(Session *s, Source *src, Item *item)
{
    Member *m;
    Binding *b;
    Resolver r;
    s->at = item->start.at;
    s->file->current = item->name;
    for (b = src->scope; b; b = b->next) {
        search_step(s);
        if (matches_name(item->name, b->name)) {
            if (b->use.live && b->use.live->module == src->module)
                fail_session(s, s->at, "NAME_DUPLICATE", "duplicate declaration",
                             "choose a new top level name");
            ambiguous(s, s->at);
        }
    }
    if (++s->members > MEMBER_BOUND)
        limit(s);
    m = reserve(s, sizeof(*m));
    m->module = src->module;
    m->name = save_text(s, item->name);
    m->full = qualified(s, m->module, m->name);
    m->uses = s->uses + s->edges;
    r = (Resolver){s, src, m, NULL, 0};
    resolve_term(&r, NULL, item->as.decl.type);
    resolve_term(&r, NULL, item->as.decl.body);
    if (m->failed)
        blocked_member(s, m, item->start.kind);
    else if (!s->db || s->db->verb != UPDATE_TEXT || !defer_member(s, m, item))
        check_member(s, m, item);
    m->next = src->members;
    src->members = m;
    expose(s, src, m, s->at);
}

static void read_module(Session *s, Source *src);

static const char *module_name(Session *s, const char *path)
{
    const char *base = strrchr(path, '/');
    size_t n;
    base = base ? base + 1 : path;
    n = strlen(base);
    if (n > 5 && !strcmp(base + n - 5, ".kiln"))
        n -= 5;
    return save_text(s, (Text){base, n});
}

static const char *relative_path(Session *s, Source *src, Token t)
{
    const char *slash = strrchr(src->path, '/');
    size_t n = slash ? (size_t)(slash + 1 - src->path) : 0;
    size_t i;
    char *out;
    if (t.text.data[1] == '/' || n + t.text.len - 2 >= 4096)
        missing(s, t.at);
    out = reserve(s, n + t.text.len);
    memcpy(out, src->path, n);
    for (i = 1; i + 1 < t.text.len; ++i) {
        char c = t.text.data[i];
        if (c == '\\') {
            c = t.text.data[++i];
            if (c == 'n')
                c = '\n';
            else if (c == 'r')
                c = '\r';
            else if (c == 't')
                c = '\t';
        }
        out[n++] = c;
    }
    return out;
}

static Source *open_source(Session *s, const char *path, Position at, File *root)
{
    struct stat st;
    Source *src;
    File *file;
    if (stat(path, &st) || !S_ISREG(st.st_mode))
        missing(s, at);
    for (src = s->sources; src; src = src->next) {
        if (src->device == (unsigned long long)st.st_dev &&
            src->inode == (unsigned long long)st.st_ino) {
            if (src->visiting)
                cycle(s, at);
            return src;
        }
    }
    if (++s->files > FILE_BOUND)
        limit(s);
    src = reserve(s, sizeof(*src));
    src->path = path;
    src->module = module_name(s, path);
    src->device = st.st_dev;
    src->inode = st.st_ino;
    src->visiting = 1;
    src->next = s->sources;
    s->sources = src;
    if (root) {
        file = root;
    } else {
        File *parent = s->file;
        char *data = reserve(s, MAX_BYTES + 1);
        size_t n;
        if (!read_regular(path, data, &n))
            missing(s, at);
        file = reserve(s, sizeof(*file));
        s->file = file;
        if (n > MAX_BYTES)
            fail_session(s, (Position){1, 1}, "LIMIT_SIZE", "file exceeds 1048576 bytes",
                         "split the file into smaller files");
        file->source = (Text){data, n};
        file->capacity = n < MAX_SLOTS / 2 ? 2 * n + 1 : MAX_SLOTS;
        file->arena = reserve(s, file->capacity * sizeof(Slot));
        if (!parse(file) || !print_file(file, s->scratch, &n))
            failed_file(s);
        s->file = parent;
    }
    src->file = file;
    read_module(s, src);
    src->visiting = 0;
    return src;
}

static void load_import(Session *s, Source *src, Item *item)
{
    Token t = item->as.import.source;
    Member *list = NULL, *m;
    Selection *sel;
    s->at = t.at;
    if (++s->imports > IMPORT_BOUND)
        limit(s);
    if (t.kind == HASH) {
        Binding *b;
        Use pin = pinned(s, t, 1);
        for (b = src->scope; b; b = b->next) {
            search_step(s);
            if (matches_name(item->name, b->name))
                ambiguous(s, t.at);
        }
        b = reserve(s, sizeof(*b));
        b->name = save_text(s, item->name);
        b->use = pin;
        b->next = src->scope;
        src->scope = b;
        return;
    }
    if (t.kind == STRING) {
        const char *path = relative_path(s, src, t);
        list = open_source(s, path, t.at, NULL)->members;
        s->at = t.at;
    } else {
        Source *supplied;
        list = stored_module(s, t);
        /* A cached module may predate a relative import in this write.
           Include its supplied members, even those still awaiting a
           name row. The stored list below also covers omitted members. */
        if (s->db->writing) {
            for (supplied = s->sources; supplied; supplied = supplied->next) {
                search_step(s);
                if (matches_name(t.text, supplied->module)) {
                    for (m = supplied->members; m; m = m->next)
                        expose(s, src, m, t.at);
                    break;
                }
            }
        }
    }
    if (!item->as.import.names) {
        for (m = list; m; m = m->next)
            expose(s, src, m, t.at);
        return;
    }
    for (sel = item->as.import.names; sel; sel = sel->next) {
        Selection *prior;
        for (m = list; m; m = m->next) {
            search_step(s);
            if (matches_name(sel->name.text, m->name))
                break;
        }
        if (!m)
            missing(s, sel->name.at);
        for (prior = item->as.import.names; prior != sel; prior = prior->next) {
            search_step(s);
            if (matches_name(prior->name.text, m->name))
                ambiguous(s, sel->name.at);
        }
        expose(s, src, m, t.at);
    }
}

static void read_module(Session *s, Source *src)
{
    File *parent = s->file;
    Item *item;
    s->file = src->file;
    if (s->db && s->db->writing) {
        register_module(s, src);
        plan_update(s, src);
    }
    for (item = src->file->items; item; item = item->next) {
        if (item->start.kind == IMPORT) {
            load_import(s, src, item);
            ++s->file->typed;
        } else {
            declare_member(s, src, item);
        }
    }
    s->file = parent;
}

void resolve_file(Session *s, const char *path)
{
    open_source(s, path, (Position){1, 1}, s->root);
}
