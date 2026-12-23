/* Rebuild text from live edges, including after a one-row rename.
   Collect the closure of pins in a separate, checked source file. */
#define _POSIX_C_SOURCE 200809L
#include "database.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct Node Node;
typedef struct View View;
typedef struct Pin Pin;
struct Node {
    View *view, *importer;
    const char *name, *full;
    Version *v;
    Node **edges;
    unsigned count;
    int emitted;
};

struct Pin {
    Pin *next;
    Version *v;
};

struct View {
    const char *module;
    const char *text;
    int state, pins, created;
    char path[4096];
};

typedef struct {
    Session *s;
    Node *nodes[MEMBER_BOUND + 1];
    View files[FILE_BOUND + 1];
    unsigned count;
    View *archive;
    Pin *pins;
    size_t used;
} Views;

static void unsupported(Session *s)
{
    store_fault(s, "EXPORT_UNSUPPORTED", "cannot preserve the module bindings",
                "split the modules or rename conflicting members");
}

static void write_error(Session *s)
{
    store_fault(s, "IO", "cannot write the export",
                "use a writable directory with fresh file names");
}

static void put_part(Views *x, const char *data, size_t n)
{
    if (n > MAX_BYTES - x->used)
        limit(x->s);
    memcpy(x->s->scratch + x->used, data, n);
    x->used += n;
}

static void put_string(Views *x, const char *str)
{
    put_part(x, str, strlen(str));
}

static void save_view(Views *x, View *view)
{
    view->text = save_text(x->s, (Text){x->s->scratch, x->used});
    x->used = 0;
}

static View *view_for(Views *x, const char *module)
{
    unsigned i;
    for (i = 0; i < x->count; ++i)
        if (!strcmp(x->files[i].module, module))
            return &x->files[i];
    return NULL;
}

static void add_pin(Views *x, const char *key, unsigned depth)
{
    Pin *pin;
    Session *s = x->s;
    sqlite3_stmt *q;
    if (depth > GRAPH_DEPTH)
        limit(s);
    for (pin = x->pins; pin; pin = pin->next) {
        search_step(s);
        if (!strcmp(pin->v->hash, key))
            return;
    }
    q = statement(s, "SELECT dep FROM deps WHERE owner=? ORDER BY slot");
    bind_text(s, q, 1, key);
    while (step_row(s, q))
        add_pin(x, column_text(s, q, 0), depth + 1);
    sqlite3_finalize(q);
    pin = reserve(s, sizeof(*pin));
    pin->v = stored_version(s, key);
    if (!pin->v)
        invalid_store(s);
    pin->next = x->pins;
    x->pins = pin;
    ++s->db->pins;
}

static void prepare_views(Views *x)
{
    Session *s = x->s;
    sqlite3_stmt *q = statement(s, "SELECT module FROM modules ORDER BY module");
    unsigned i;
    while (step_row(s, q)) {
        const char *module = column_text(s, q, 0);
        if (!is_name(module, 1))
            invalid_store(s);
        if (x->count == FILE_BOUND)
            limit(s);
        x->files[x->count++].module = module;
    }
    sqlite3_finalize(q);
    s->db->changes = (int)x->count;
    q = statement(s, "SELECT id,module,name,hash FROM names ORDER BY id");
    while (step_row(s, q)) {
        Node *n = reserve(s, sizeof(*n));
        n->view = view_for(x, column_text(s, q, 1));
        n->name = column_text(s, q, 2);
        n->v = stored_version(s, column_text(s, q, 3));
        if (!n->v || !n->view || !is_name(n->name, 0))
            invalid_store(s);
        n->full = qualified(s, n->view->module, n->name);
        n->count = reference_count(n->v->text);
        if (n->count > EDGE_BOUND - s->edges)
            limit(s);
        s->edges += n->count;
        n->edges = reserve(s, n->count * sizeof(Node *));
        x->nodes[column_id(s, q, 0)] = n;
    }
    sqlite3_finalize(q);
    q = statement(s, "SELECT owner,slot,target FROM links");
    while (step_row(s, q)) {
        Node *n = x->nodes[column_id(s, q, 0)];
        Node *target = x->nodes[column_id(s, q, 2)];
        int slot = sqlite3_column_int(q, 1);
        if (!n || !target || slot < 1 || (unsigned)slot > n->count)
            invalid_store(s);
        n->edges[slot - 1] = target;
    }
    sqlite3_finalize(q);
    for (i = 1; i <= MEMBER_BOUND; ++i) {
        Node *n = x->nodes[i];
        unsigned j;
        const char *p;
        if (!n)
            continue;
        p = n->v->text;
        for (j = 0; j < n->count; ++j) {
            p = next_reference(p) + 1;
            if (!n->edges[j]) {
                add_pin(x, save_text(s, (Text){p, HASH_LEN}), 1);
                n->view->pins = 1;
            } else if (strncmp(p, n->edges[j]->v->hash, HASH_LEN)) {
                invalid_store(s);
            }
            p += HASH_LEN;
        }
    }
}

/* A previous export can already supply this exact pin closure.
   Preserve any other module, even one with the usual archive name. */
static int matches_archive(Views *x, View *view)
{
    unsigned i, members = 0;
    for (i = 1; i <= MEMBER_BOUND; ++i) {
        Node *n = x->nodes[i];
        unsigned j;
        Pin *pin;
        if (!n || n->view != view)
            continue;
        if (n->name[0] != 'p' || strcmp(n->name + 1, n->v->hash))
            return 0;
        for (j = 0; j < n->count; ++j)
            if (n->edges[j])
                return 0;
        for (pin = x->pins; pin && pin->v != n->v; pin = pin->next)
            search_step(x->s);
        if (!pin)
            return 0;
        ++members;
    }
    return members == x->s->db->pins;
}

static void write_archive(Views *x)
{
    unsigned i = 0;
    char name[32] = "KilnPins";
    Pin *pin, *top = NULL;
    if (!x->pins)
        return;
    while ((x->archive = view_for(x, name)) && !matches_archive(x, x->archive))
        snprintf(name, sizeof(name), "KilnPins%u", ++i);
    if (!x->archive) {
        x->archive = &x->files[x->count++];
        x->archive->module = save_text(x->s, (Text){name, strlen(name)});
    }
    while (x->pins) {
        Pin *next = x->pins->next;
        x->pins->next = top;
        top = x->pins;
        x->pins = next;
    }
    for (pin = top; pin; pin = pin->next) {
        const char *kind = kind_name(pin->v->kind);
        put_string(x, kind);
        put_string(x, " p");
        put_string(x, pin->v->hash);
        put_string(x, pin->v->text + strlen(kind) + 2);
    }
    save_view(x, x->archive);
    x->archive->state = 2;
}

static void emit_node(Views *x, Node *n, unsigned depth)
{
    unsigned i;
    const char *kind, *p;
    if (n->emitted)
        return;
    if (depth > GRAPH_DEPTH)
        limit(x->s);
    for (i = 0; i < n->count; ++i)
        if (n->edges[i] && n->edges[i]->view == n->view)
            emit_node(x, n->edges[i], depth + 1);
    kind = kind_name(n->v->kind);
    put_string(x, kind);
    put_string(x, " ");
    put_string(x, n->name);
    p = n->v->text + strlen(kind) + 2;
    for (i = 0; i < n->count; ++i) {
        const char *at = next_reference(p);
        put_part(x, p, (size_t)(at - p));
        if (n->edges[i])
            put_string(x, n->edges[i]->full);
        else
            put_part(x, at, HASH_LEN + 1);
        p = at + HASH_LEN + 1;
    }
    put_string(x, p);
    n->emitted = 1;
}

static void emit_module(Views *x, View *view)
{
    unsigned i, j;
    if (view->state == 1)
        unsupported(x->s);
    if (view->state == 2)
        return;
    view->state = 1;
    for (i = 1; i <= MEMBER_BOUND; ++i) {
        Node *n = x->nodes[i];
        if (!n || n->view != view)
            continue;
        for (j = 0; j < n->count; ++j) {
            Node *e = n->edges[j];
            if (e && e->view != view)
                emit_module(x, e->view);
        }
    }
    if (view->pins) {
        put_string(x, "import \"");
        put_string(x, x->archive->module);
        put_string(x, ".kiln\"\n");
    }
    for (i = 1; i <= MEMBER_BOUND; ++i) {
        Node *n = x->nodes[i];
        if (!n || n->view != view)
            continue;
        for (j = 0; j < n->count; ++j) {
            Node *e = n->edges[j];
            if (e && e->view != view && e->importer != view) {
                put_string(x, "import \"");
                put_string(x, e->view->module);
                put_string(x, ".kiln\" (");
                put_string(x, e->name);
                put_string(x, ")\n");
                e->importer = view;
            }
        }
    }
    for (i = 1; i <= MEMBER_BOUND; ++i)
        if (x->nodes[i] && x->nodes[i]->view == view)
            emit_node(x, x->nodes[i], 1);
    save_view(x, view);
    view->state = 2;
}

/* Check the exported files against no database. In particular a pin
   cannot succeed by looking up the original database by accident. */
static int same_bindings(Views *x, View *view, Source *src)
{
    Member *m;
    for (m = src->members; m; m = m->next) {
        Node *n = NULL;
        unsigned i;
        if (view == x->archive) {
            if (m->name[0] != 'p' || strcmp(m->name + 1, m->version->hash))
                return 0;
            continue;
        }
        for (i = 1; i <= MEMBER_BOUND; ++i)
            if (x->nodes[i] && !strcmp(x->nodes[i]->full, m->full)) {
                n = x->nodes[i];
                break;
            }
        if (!n || strcmp(n->v->hash, m->version->hash) || n->count != m->count)
            return 0;
        for (i = 0; i < n->count; ++i) {
            Member *live = m->uses[i].live;
            if (!!live != !!n->edges[i] || (live && strcmp(live->full, n->edges[i]->full)))
                return 0;
        }
    }
    return 1;
}

static int validate(Views *x, View *view)
{
    Session *s = calloc(1, sizeof(*s));
    File root = {0};
    int ok = 0;
    if (!s)
        return 0;
    s->root = &root;
    if (!setjmp(s->stop)) {
        size_t length;
        begin_session(s);
        root.arena = reserve(s, MAX_SLOTS * sizeof(Slot));
        if (read_source(&root, view->path, reserve(s, MAX_BYTES + 1)) &&
            parse(&root) && print_file(&root, s->scratch, &length) &&
            length == root.source.len && length == strlen(view->text) &&
            !memcmp(s->scratch, view->text, length) &&
            !memcmp(s->scratch, root.source.data, length)) {
            Source *src;
            resolve_file(s, view->path);
            for (src = s->sources; src && src->file != &root; src = src->next)
                ;
            ok = src && same_bindings(x, view, src);
        }
    }
    /* Only the verdict escapes validation. After a longjmp the local
       root may be indeterminate, so skip copying its diagnostic. */
    s->root = NULL;
    release_session(s);
    return ok;
}

static int write_view(View *view, const char *dir)
{
    int fd, n;
    size_t used = 0, length = strlen(view->text);
    n = snprintf(view->path, sizeof(view->path), "%s/%s.kiln", dir, view->module);
    if (n < 0 || (size_t)n >= sizeof(view->path))
        return 0;
    fd = open(view->path, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0)
        return 0;
    view->created = 1;
    while (used < length) {
        ssize_t result = write(fd, view->text + used, length - used);
        if (result < 0 && errno == EINTR)
            continue;
        if (result <= 0)
            break;
        used += (size_t)result;
    }
    return !close(fd) && used == length;
}

void export_store(Session *s, const char *dir)
{
    Views *x = reserve(s, sizeof(*x));
    unsigned i;
    int valid = 1;
    struct stat st;
    x->s = s;
    begin_session(s);
    prepare_views(x);
    write_archive(x);
    for (i = 0; i < x->count; ++i)
        if (&x->files[i] != x->archive)
            emit_module(x, &x->files[i]);
    if ((mkdir(dir, 0755) && errno != EEXIST) ||
        stat(dir, &st) || !S_ISDIR(st.st_mode))
        write_error(s);
    for (i = 0; i < x->count; ++i)
        if (!write_view(&x->files[i], dir))
            break;
    if (i == x->count)
        for (i = 0; i < x->count; ++i)
            if (!validate(x, &x->files[i])) {
                valid = 0;
                break;
            }
    if (i != x->count) {
        for (i = 0; i < x->count; ++i)
            if (x->files[i].created)
                unlink(x->files[i].path);
        if (valid)
            write_error(s);
        unsupported(s);
    }
}
