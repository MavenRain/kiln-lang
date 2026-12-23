#include "database.h"

#include <string.h>

/* Split the last component so a qualified lookup uses the unique
   (module,name) index. A short name must identify exactly one row. */
int member_id(Session *s, const char *name)
{
    const char *dot = strrchr(name, '.');
    sqlite3_stmt *q;
    int id;
    if (!is_name(name, 1))
        bad_name(s);
    if (dot) {
        q = statement(s, "SELECT id FROM names WHERE module=? AND name=?");
        bind_text(s, q, 1, save_text(s, (Text){name, (size_t)(dot-name)}));
        bind_text(s, q, 2, dot + 1);
    } else {
        q = statement(s, "SELECT id FROM names WHERE name=? LIMIT 2");
        bind_text(s, q, 1, name);
    }
    if (!step_row(s, q))
        no_entry(s);
    id = column_id(s, q, 0);
    if (step_row(s, q))
        store_fault(s, "STORE_AMBIGUOUS", "ambiguous store name", "give the qualified name");
    sqlite3_finalize(q);
    return id;
}

void rename_member(Session *s, const char *name, const char *new_name)
{
    int id = member_id(s, name);
    sqlite3_stmt *q;
    if (!is_name(new_name, 0))
        bad_name(s);
    q = statement(s, "SELECT module,EXISTS(SELECT 1 FROM names x"
                     " WHERE x.module=n.module AND x.name=?) FROM names n WHERE n.id=?");
    bind_text(s, q, 1, new_name);
    bind_id(s, q, 2, id);
    if (!step_row(s, q))
        invalid_store(s);
    if (!is_name(qualified(s, column_text(s, q, 0), new_name), 1))
        bad_name(s);
    if (sqlite3_column_int(q, 1))
        conflict(s, (Position){0, 0});
    done_row(s, q);
    q = statement(s, "UPDATE names SET name=? WHERE id=?");
    bind_text(s, q, 1, new_name);
    bind_id(s, q, 2, id);
    done_row(s, q);
    s->db->changes = sqlite3_total_changes(s->db->handle);
    if (s->db->changes != 1)
        invalid_store(s);
}

const char *key_hash(Session *s, const char *argument, int require_hash)
{
    char key[HASH_LEN + 1];
    const char *hash;
    sqlite3_stmt *q;
    if (hash_text((Text){argument, strlen(argument)}, key)) {
        q = statement(s, "SELECT hash FROM defs WHERE hash=?");
        bind_text(s, q, 1, key);
    } else {
        if (require_hash)
            no_entry(s);
        q = statement(s, "SELECT hash FROM names WHERE id=?");
        bind_id(s, q, 1, member_id(s, argument));
    }
    if (!step_row(s, q))
        no_entry(s);
    hash = column_text(s, q, 0);
    done_row(s, q);
    return hash;
}

typedef enum { BY_ID, BY_HASH, BY_KEY, SIGNATURE } Argument;
typedef struct {
    const char *name;
    Argument arg;
    const char *sql;
} FormQuery;

static const FormQuery queries[] = {
    {"name", BY_ID, "SELECT module||'.'||name,hash FROM names WHERE id=?"},
    {"hash", BY_HASH, "SELECT kind,type_hash,text FROM defs WHERE hash=?"},
    {"refs", BY_KEY, "SELECT DISTINCT dep FROM deps WHERE owner=? ORDER BY dep"},
    {"callers", BY_KEY, "SELECT DISTINCT owner FROM deps WHERE dep=? ORDER BY owner"},
    {"type", BY_KEY, "SELECT type_hash,type FROM defs WHERE hash=?"},
    {"dependents", BY_KEY,
     "WITH RECURSIVE reached(h) AS (SELECT owner FROM deps WHERE dep=?"
     " UNION SELECT owner FROM deps JOIN reached ON deps.dep=reached.h)"
     " SELECT h FROM reached ORDER BY h"},
    {"find-by-signature", SIGNATURE,
     "SELECT n.module||'.'||n.name,n.hash FROM names n JOIN defs d ON n.hash=d.hash"
     " WHERE d.kind='def' AND d.type_hash=? ORDER BY 1"},
    {"history", BY_ID, "SELECT hash FROM history WHERE id=? ORDER BY seq"},
    {"affected", BY_ID,
     "WITH RECURSIVE reach(id) AS (SELECT ? UNION SELECT owner FROM links"
     " JOIN reach ON links.target=reach.id)"
     " SELECT n.module||'.'||n.name,o.kind FROM reach r JOIN names n ON n.id=r.id"
     " JOIN obligations o ON o.id=r.id ORDER BY 1"}
};

int query_form(const char *form)
{
    size_t i;
    for (i = 0; i < sizeof(queries) / sizeof(queries[0]); ++i)
        if (!strcmp(form, queries[i].name))
            return (int)i;
    return -1;
}

void run_query(Session *s, const char *form, const char *argument)
{
    const FormQuery *f = &queries[query_form(form)];
    sqlite3_stmt *q = statement(s, f->sql);
    QueryRow **tail = &s->db->query;
    unsigned rows = 0;
    size_t total = 0;
    if (f->arg == BY_ID)
        bind_id(s, q, 1, member_id(s, argument));
    else if (f->arg == SIGNATURE)
        bind_text(s, q, 1, signature_hash(s, argument));
    else
        bind_text(s, q, 1, key_hash(s, argument, f->arg == BY_HASH));
    while (step_row(s, q)) {
        int i;
        QueryRow *row = reserve(s, sizeof(*row));
        row->count = sqlite3_column_count(q);
        if (++rows > EDGE_BOUND || row->count > 3)
            limit(s);
        for (i = 0; i < row->count; ++i) {
            row->fields[i] = column_text(s, q, i);
            total += strlen(row->fields[i]);
            if (total > 4 * MAX_BYTES)
                limit(s);
        }
        *tail = row;
        tail = &row->next;
    }
    sqlite3_finalize(q);
}
