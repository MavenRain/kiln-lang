#include "database.h"

#include <string.h>

/* Register the full work list before running dependent code. A failed
   prerequisite leaves its dependents blocked (null in the result). */
static ResultRow *obligation(Session *s, const char *name, Kind kind)
{
    Database *db = s->db;
    unsigned i;
    ResultRow *r;
    if (kind != LAW && kind != TEST && kind != CONTRACT && kind != PROVE)
        return NULL;
    for (i = 0; i < db->results; ++i) {
        search_step(s);
        if (!strcmp(db->rows[i].name, name))
            return &db->rows[i];
    }
    if (db->results == MEMBER_BOUND)
        limit(s);
    r = &db->rows[db->results++];
    *r = (ResultRow){name, kind_name(kind), -1};
    return r;
}

static void identify(Session *s, Member *m)
{
    sqlite3_stmt *q;
    if (m->id)
        return;
    q = statement(s, "SELECT id FROM names WHERE module=? AND name=?");
    bind_text(s, q, 1, m->module);
    bind_text(s, q, 2, m->name);
    if (step_row(s, q)) {
        m->id = column_id(s, q, 0);
        done_row(s, q);
    } else {
        sqlite3_finalize(q);
    }
}

static void affected(Session *s);

void plan_update(Session *s, Source *src)
{
    Item *item;
    if (s->db->verb != UPDATE_TEXT)
        return;
    for (item = src->file->items; item; item = item->next) {
        Member m = {0};
        if (item->start.kind == IMPORT)
            continue;
        m.module = src->module;
        m.name = save_text(s, item->name);
        identify(s, &m);
        if (m.id)
            s->db->job[m.id].affected = 1;
        obligation(s, qualified(s, m.module, m.name), item->start.kind);
    }
    affected(s);
}

/* A failed binding occupies its spelling only. A later use blocks
   the whole item. No version, value or database row comes from it. */
void blocked_member(Session *s, Member *m, Kind kind)
{
    Database *db = s->db;
    identify(s, m);
    if (m->id) {
        Job *job = &db->job[m->id];
        job->failed = job->affected = job->finished = 1;
    }
    obligation(s, m->full, kind);
    m->failed = 1;
    if (s->file->error.code && !db->first.code)
        db->first = s->file->error;
    s->file->error = (Diagnostic){0};
    s->file->current = (Text){0};
}

static int links_changed(Session *s, Member *m)
{
    sqlite3_stmt *q = statement(s, "SELECT slot,target FROM links WHERE owner=? ORDER BY slot");
    int different = 0;
    unsigned i;
    bind_id(s, q, 1, m->id);
    for (i = 0; i < m->count; ++i) {
        Member *target = m->uses[i].live;
        if (target && (!step_row(s, q) || sqlite3_column_int(q, 0) != (int)i + 1 ||
                       column_id(s, q, 1) != target->id)) {
            different = 1;
            break;
        }
    }
    if (!different)
        different = step_row(s, q);
    sqlite3_finalize(q);
    return different;
}

static void publish_member(Session *s, Member *m, int changed, int rewire)
{
    Version *v = m->version;
    sqlite3_stmt *q;
    unsigned i;
    if (!m->id) {
        sqlite3_int64 id;
        q = statement(s, "INSERT INTO names(module,name,hash) VALUES(?,?,?)");
        bind_text(s, q, 1, m->module);
        bind_text(s, q, 2, m->name);
        bind_text(s, q, 3, v->hash);
        done_row(s, q);
        id = sqlite3_last_insert_rowid(s->db->handle);
        if (id <= 0 || id > MEMBER_BOUND)
            limit(s);
        m->id = (int)id;
    } else if (changed) {
        q = statement(s, "UPDATE names SET hash=? WHERE id=?");
        bind_text(s, q, 1, v->hash);
        bind_id(s, q, 2, m->id);
        done_row(s, q);
    }
    if (rewire) {
        q = statement(s, "DELETE FROM links WHERE owner=?");
        bind_id(s, q, 1, m->id);
        done_row(s, q);
        for (i = 0; i < m->count; ++i) {
            Member *target = m->uses[i].live;
            if (target) {
                q = statement(s, "INSERT INTO links(owner,slot,target) VALUES(?,?,?)");
                bind_id(s, q, 1, m->id);
                bind_id(s, q, 2, (int)i + 1);
                bind_id(s, q, 3, target->id);
                done_row(s, q);
            }
        }
    }
    if (changed) {
        q = statement(s, "INSERT INTO history(id,hash) VALUES(?,?)");
        bind_id(s, q, 1, m->id);
        bind_text(s, q, 2, v->hash);
        done_row(s, q);
    }
    if (v->kind == LAW || v->kind == TEST || v->kind == CONTRACT || v->kind == PROVE) {
        q = statement(s, "INSERT OR REPLACE INTO obligations(id,kind,hash) VALUES(?,?,?)");
        bind_id(s, q, 1, m->id);
        bind_text(s, q, 2, kind_name(v->kind));
        bind_text(s, q, 3, v->hash);
        done_row(s, q);
        q = statement(s, "INSERT INTO results(id,kind,hash,ok) VALUES(?,?,?,1)");
        bind_id(s, q, 1, m->id);
        bind_text(s, q, 2, kind_name(v->kind));
        bind_text(s, q, 3, v->hash);
        done_row(s, q);
    }
}

/* Compare all non-reference bytes, slot order and each dependency
   type. The type hash includes any term that occurs in the signature.
   Even matching signatures cannot discharge a value-sensitive check. */
static int reusable(Session *s, Member *m, Version *old, Version *v)
{
    const char *a = old->text, *b = v->text;
    const char *ref = next_reference(a);
    sqlite3_stmt *q;
    unsigned i = 0;
    int ok = 1;
    if (!old->independent || strcmp(old->type_hash, v->type_hash))
        return 0;
    q = statement(s, "SELECT d.type_hash FROM deps e JOIN defs d ON d.hash=e.dep"
                     " WHERE e.owner=? ORDER BY e.slot");
    bind_text(s, q, 1, old->hash);
    while (*a && *a == *b) {
        if (a == ref) {
            if (i >= m->count || !step_row(s, q) ||
                strcmp(column_text(s, q, 0), m->uses[i++].version->type_hash)) {
                ok = 0;
                break;
            }
            a += HASH_LEN;
            b += HASH_LEN;
            ref = next_reference(a + 1);
        }
        ++a;
        ++b;
    }
    ok = ok && !*a && !*b && i == m->count && !step_row(s, q);
    sqlite3_finalize(q);
    return ok;
}

static Version *previous(Session *s, Member *m)
{
    sqlite3_stmt *q;
    Version *old;
    if (!m->id)
        return NULL;
    q = statement(s, "SELECT hash FROM names WHERE id=?");
    bind_id(s, q, 1, m->id);
    if (!step_row(s, q))
        invalid_store(s);
    old = stored_version(s, column_text(s, q, 0));
    if (!old)
        invalid_store(s);
    done_row(s, q);
    return old;
}

int database_member(Session *s, Member *m, Item *item, Version *v, Global **links)
{
    Database *db = s->db;
    Version *old, *cached;
    ResultRow *row;
    int changed, rewire;
    unsigned base;
    if (!is_name(m->full, 1))
        bad_name(s);
    identify(s, m);
    old = previous(s, m);
    changed = !old || strcmp(old->hash, v->hash);
    rewire = !old || links_changed(s, m);
    if (old && ((db->verb == ADD_TEXT && (changed || rewire)) || old->kind != v->kind))
        conflict(s, s->at);
    row = obligation(s, m->full, v->kind);
    cached = stored_version(s, v->hash);
    if (!row && cached) {
        v = cached;
        ++db->known;
        ++s->file->typed;
    } else if (!row && old && reusable(s, m, old, v)) {
        v->independent = 1;
        v->length = old->length;
        v->program = old->program;
        restore_program(s, v, links, m->count);
        ++db->reused;
        ++s->file->typed;
    } else {
        base = s->kernel->fresh;
        v->checked = check_resolved(s->kernel, s->file, item, links);
        if (row)
            row->passed = v->checked != NULL;
        if (!v->checked)
            return 0;
        if (!row)
            ++db->checked;
        if (!cached) {
            v->independent = s->kernel->independent;
            encode_program(s, v, base, links, m->count);
        }
    }
    s->file->current = (Text){0};
    m->version = v;
    if (!cached) {
        store_version(s, m);
        v->next = s->versions;
        s->versions = v;
    }
    publish_member(s, m, changed, rewire);
    db->job[m->id].version = v;
    db->job[m->id].finished = 1;
    if (changed || rewire)
        db->job[m->id].affected = 1;
    return 1;
}

/* A named import can still point at the old version of an omitted
   caller. Keep the resolved slots, but wait to hash or check the item
   until all supplied files are known and those callers are current. */
int defer_member(Session *s, Member *m, Item *item)
{
    Database *db = s->db;
    Job *job;
    unsigned i;
    if (!db->first_pending) {
        for (i = 0; i < m->count; ++i) {
            Use *u = &m->uses[i];
            if (u->live && db->job[u->live->id].version != u->version)
                break;
        }
        if (i == m->count)
            return 0;
    }
    identify(s, m);
    job = m->id ? &db->job[m->id] : reserve(s, sizeof(*job));
    job->affected = 1;
    job->member = m;
    job->file = s->file;
    job->item = item;
    m->pending = job;
    if (db->last_pending)
        db->last_pending->next = job;
    else
        db->first_pending = job;
    db->last_pending = job;
    s->file->current = (Text){0};
    return 1;
}

static void affected(Session *s)
{
    Database *db = s->db;
    int *queue = reserve(s, MEMBER_BOUND * sizeof(int));
    int i, n = 0;
    sqlite3_stmt *q;
    for (i = 1; i <= MEMBER_BOUND; ++i)
        if (db->job[i].affected)
            queue[n++] = i;
    for (i = 0; i < n; ++i) {
        q = statement(s, "SELECT owner FROM links WHERE target=?");
        bind_id(s, q, 1, queue[i]);
        while (step_row(s, q)) {
            int id = column_id(s, q, 0);
            if (!db->job[id].affected) {
                db->job[id].affected = 1;
                queue[n++] = id;
            }
        }
        sqlite3_finalize(q);
    }
    q = statement(s, "SELECT n.id,n.module||'.'||n.name,o.kind FROM names n"
                     " JOIN obligations o ON n.id=o.id");
    while (step_row(s, q))
        if (db->job[column_id(s, q, 0)].affected)
            obligation(s, column_text(s, q, 1), stored_kind(s, column_text(s, q, 2)));
    sqlite3_finalize(q);
}

/* Read a prior resolved term, replacing only live hash occurrences.
   A stored error position is in this single canonical item. */
static Member *read_member(Session *s, int id, File *file)
{
    Member *m = reserve(s, sizeof(*m));
    sqlite3_stmt *q = statement(s, "SELECT n.module,n.name,d.text FROM names n"
                                 " JOIN defs d ON n.hash=d.hash WHERE n.id=?");
    const char *text;
    size_t len;
    bind_id(s, q, 1, id);
    if (!step_row(s, q))
        invalid_store(s);
    m->id = id;
    m->module = column_text(s, q, 0);
    m->name = column_text(s, q, 1);
    m->full = qualified(s, m->module, m->name);
    m->revisiting = 1;
    text = column_text(s, q, 2);
    done_row(s, q);
    if (!is_name(m->module, 1) || !is_name(m->name, 0))
        invalid_store(s);
    len = strlen(text);
    file->source = (Text){text, len};
    file->capacity = len < MAX_SLOTS / 2 ? 2 * len + 1 : MAX_SLOTS;
    file->arena = reserve(s, file->capacity * sizeof(Slot));
    if (!parse(file) || file->parsed != 1 || file->items->start.kind == IMPORT)
        invalid_store(s);
    file->items->name = (Text){m->name, strlen(m->name)};
    file->current = file->items->name;
    return m;
}

static void recheck(Session *s, int id)
{
    File *file = reserve(s, sizeof(*file));
    Member *m;
    Use *uses;
    unsigned count;
    sqlite3_stmt *q;
    file->current = (Text){0};
    s->file = file;
    s->at = (Position){1, 1};
    m = read_member(s, id, file);
    count = reference_count(file->source.data);
    if (count > EDGE_BOUND)
        limit(s);
    uses = reserve(s, count * sizeof(*uses));
    q = statement(s, "SELECT l.slot,l.target,n.hash,n.name FROM links l JOIN names n"
                     " ON n.id=l.target WHERE l.owner=? ORDER BY l.slot");
    bind_id(s, q, 1, id);
    while (step_row(s, q)) {
        int i = sqlite3_column_int(q, 0);
        Use *u;
        if (i <= 0 || (unsigned)i > count)
            invalid_store(s);
        u = &uses[i-1];
        u->live = reserve(s, sizeof(Member));
        u->live->id = column_id(s, q, 1);
        u->live->name = column_text(s, q, 3);
        u->version = stored_version(s, column_text(s, q, 2));
        if (!u->version)
            invalid_store(s);
    }
    sqlite3_finalize(q);
    revisit(s, m, file->items, uses, count);
    if (file->error.code) {
        if (!s->db->first.code)
            s->db->first = file->error;
        s->db->job[id].failed = 1;
    }
    s->file = s->root;
}

static void refresh(Session *s, Job *job, int id, unsigned depth);

/* A pin missing from the database may refer to a declaration that
   was waiting for a live input. Only its original prefix is visible. */
static Version *bind_pin(Session *s, PendingPin *pin, unsigned depth)
{
    Job *job;
    if (pin->version)
        return pin->version;
    for (job = s->db->first_pending; job; job = job->next) {
        search_step(s);
        if (!job->visiting)
            refresh(s, job, job->member->id, depth + 1);
        if (job->version && !strcmp(job->version->hash, pin->hash))
            return pin->version = job->version;
        if (job == pin->through)
            break;
    }
    s->file = pin->file;
    s->file->current = pin->name;
    missing(s, pin->at);
    return NULL;
}

static void check_pending(Session *s, Job *job, unsigned depth)
{
    Member *m = job->member;
    unsigned i;
    for (i = 0; i < m->count; ++i) {
        Use *u = &m->uses[i];
        Member *target = u->live;
        Job *input;
        if (u->pin) {
            u->version = bind_pin(s, u->pin, depth);
            memcpy(u->slot, u->version->hash, HASH_LEN);
        }
        if (!target)
            continue;
        input = target->pending ? target->pending : &s->db->job[target->id];
        refresh(s, input, target->id, depth + 1);
        if (input->failed)
            job->failed = 1;
        else if (input->version) {
            u->version = input->version;
            memcpy(u->slot, u->version->hash, HASH_LEN);
        }
    }
    s->file = job->file;
    s->at = job->item->start.at;
    s->file->current = job->item->name;
    if (job->failed)
        blocked_member(s, m, job->item->start.kind);
    else
        check_member(s, m, job->item);
    job->failed = m->failed;
    job->version = m->version;
    s->file = s->root;
}

static void refresh(Session *s, Job *job, int id, unsigned depth)
{
    Database *db = s->db;
    sqlite3_stmt *q;
    if (job->finished || !job->affected)
        return;
    if (job->visiting)
        cycle(s, job->item ? job->item->start.at : s->at);
    if (depth > GRAPH_DEPTH)
        limit(s);
    job->visiting = 1;
    if (job->member) {
        check_pending(s, job, depth);
    } else {
        q = statement(s, "SELECT target FROM links WHERE owner=? ORDER BY slot");
        bind_id(s, q, 1, id);
        while (step_row(s, q)) {
            int target = column_id(s, q, 0);
            refresh(s, &db->job[target], target, depth + 1);
            if (db->job[target].failed)
                job->failed = 1;
        }
        sqlite3_finalize(q);
        if (!job->failed)
            recheck(s, id);
    }
    job->finished = 1;
    job->visiting = 0;
}

void refresh_dependents(Session *s)
{
    int i;
    Job *job;
    affected(s);
    for (job = s->db->first_pending; job; job = job->next) {
        PendingPin *pin;
        refresh(s, job, job->member->id, 1);
        for (pin = job->pins; pin; pin = pin->next)
            bind_pin(s, pin, 0);
    }
    for (i = 1; i <= MEMBER_BOUND; ++i)
        if (s->db->job[i].affected)
            refresh(s, &s->db->job[i], i, 1);
    if (s->db->first.code) {
        s->root->error = s->db->first;
        failed_file(s);
    }
}
