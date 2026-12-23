#include "database.h"

#include <string.h>

const char *kind_name(Kind k)
{
    if (k == DEF)
        return "def";
    if (k == TOOL)
        return "tool";
    if (k == RULE)
        return "rule";
    if (k == TARGET)
        return "target";
    if (k == PROVE)
        return "prove";
    if (k == TEST)
        return "test";
    if (k == CONTRACT)
        return "contract";
    return "law";
}

Kind stored_kind(Session *s, const char *name)
{
    if (!strcmp(name, "def"))
        return DEF;
    if (!strcmp(name, "tool"))
        return TOOL;
    if (!strcmp(name, "rule"))
        return RULE;
    if (!strcmp(name, "target"))
        return TARGET;
    if (!strcmp(name, "prove"))
        return PROVE;
    if (!strcmp(name, "test"))
        return TEST;
    if (!strcmp(name, "contract"))
        return CONTRACT;
    if (strcmp(name, "law"))
        invalid_store(s);
    return LAW;
}

int is_name(const char *name, int qualified)
{
    File f = {0};
    Lexer lexing = {0};
    Token token;
    f.source = (Text){name, strlen(name)};
    lexing.file = &f;
    lexing.at = (Position){1, 1};
    token = lex(&lexing);
    return (token.kind == NAME || (qualified && token.kind == QUALIFIED)) &&
           token.text.len == f.source.len;
}

/* Detect damage to the derived program independently of the public
   content identity. This checksum is not a signature on a database. */
static void checksum(Session *s, Version *v, char sum[HASH_LEN + 1])
{
    size_t n = 2 * HASH_LEN + 2;
    unsigned char *p = reserve(s, n + v->length);
    memcpy(p, v->hash, HASH_LEN);
    memcpy(p + HASH_LEN, v->type_hash, HASH_LEN);
    p[n-2] = (unsigned char)v->kind;
    p[n-1] = v->independent;
    memcpy(p + n, v->program, v->length);
    sha3_256(sum, p, n + v->length);
}

static void verify_text(Session *s, Version *v)
{
    char key[HASH_LEN + 1];
    size_t n = strlen(v->text);
    const char *op = kind_name(v->kind);
    if (strncmp(v->text, op, strlen(op)) || !n || v->text[n-1] != '\n')
        invalid_store(s);
    memcpy(s->scratch, "kiln-v1\n", 8);
    memcpy(s->scratch + 8, v->text, n);
    sha3_256(key, s->scratch, n + 8);
    if (strcmp(key, v->hash))
        invalid_store(s);
    n = strlen(v->type);
    memcpy(s->scratch, "kiln-type-v1\n", 13);
    memcpy(s->scratch + 13, v->type, n);
    s->scratch[n+13] = '\n';
    sha3_256(key, s->scratch, n + 14);
    if (strcmp(key, v->type_hash))
        invalid_store(s);
}

/* Resolved text has no comments. A string can contain a hash mark
   or an escaped quote. Only a hash token takes a dependency slot. */
const char *next_reference(const char *text)
{
    int quoted = 0;
    for (; *text; ++text) {
        if (*text == '"')
            quoted = !quoted;
        else if (quoted && *text == '\\' && text[1])
            ++text;
        else if (!quoted && *text == '#')
            return text;
    }
    return NULL;
}

unsigned reference_count(const char *text)
{
    unsigned n = 0;
    while ((text = next_reference(text)) != NULL) {
        ++n;
        ++text;
    }
    return n;
}

static void load_program(Session *s, Version *v)
{
    const char *p = v->text;
    sqlite3_stmt *q;
    unsigned i, count = reference_count(p);
    Global **links;
    if (count > EDGE_BOUND)
        limit(s);
    links = reserve(s, (count + 1) * sizeof(*links));
    q = statement(s, "SELECT slot,dep FROM deps WHERE owner=? ORDER BY slot");
    bind_text(s, q, 1, v->hash);
    p = v->text;
    for (i = 0; i < count; ++i) {
        const char *hash;
        Version *child;
        if (!step_row(s, q) || sqlite3_column_int(q, 0) != (int)i + 1)
            invalid_store(s);
        hash = column_text(s, q, 1);
        p = next_reference(p);
        if (!p || strlen(hash) != HASH_LEN || strncmp(++p, hash, HASH_LEN))
            invalid_store(s);
        p += HASH_LEN;
        child = stored_version(s, hash);
        if (!child || !child->checked)
            invalid_store(s);
        links[i] = child->checked;
        if (v->height <= child->height)
            v->height = child->height + 1;
    }
    done_row(s, q);
    restore_program(s, v, links, count);
}

Version *stored_version(Session *s, const char *hash)
{
    Version *v = known_version(s, hash);
    const char *type_hash, *seal;
    const void *blob;
    sqlite3_stmt *q;
    char sum[HASH_LEN + 1];
    if (v) {
        if (v->loading)
            invalid_store(s);
        return v;
    }
    if (!s->db)
        return NULL;
    if (++s->db->depth > GRAPH_DEPTH)
        limit(s);
    q = statement(s, "SELECT kind,text,type,type_hash,program,independent,seal "
                     "FROM defs WHERE hash=?");
    bind_text(s, q, 1, hash);
    if (!step_row(s, q)) {
        sqlite3_finalize(q);
        --s->db->depth;
        return NULL;
    }
    v = reserve(s, sizeof(*v));
    if (strlen(hash) != HASH_LEN)
        invalid_store(s);
    memcpy(v->hash, hash, HASH_LEN);
    v->kind = stored_kind(s, column_text(s, q, 0));
    v->text = column_text(s, q, 1);
    v->type = column_text(s, q, 2);
    type_hash = column_text(s, q, 3);
    if (strlen(type_hash) != HASH_LEN)
        invalid_store(s);
    memcpy(v->type_hash, type_hash, HASH_LEN);
    blob = sqlite3_column_blob(q, 4);
    v->length = (unsigned)sqlite3_column_bytes(q, 4);
    if (!blob || !v->length || v->length > 4 * MAX_BYTES)
        invalid_store(s);
    v->program = reserve(s, v->length);
    memcpy(v->program, blob, v->length);
    v->independent = sqlite3_column_int(q, 5);
    if (v->independent != 0 && v->independent != 1)
        invalid_store(s);
    seal = column_text(s, q, 6);
    done_row(s, q);
    verify_text(s, v);
    checksum(s, v, sum);
    if (strcmp(seal, sum))
        invalid_store(s);
    v->next = s->versions;
    s->versions = v;
    v->loading = 1;
    v->height = 1;
    load_program(s, v);
    v->loading = 0;
    --s->db->depth;
    return v;
}

void store_version(Session *s, Member *m)
{
    Version *v = m->version;
    char seal[HASH_LEN + 1];
    sqlite3_stmt *q;
    unsigned i;
    checksum(s, v, seal);
    q = statement(s, "INSERT INTO defs(hash,kind,text,type,type_hash,program,independent,seal)"
                     " VALUES(?,?,?,?,?,?,?,?)");
    bind_text(s, q, 1, v->hash);
    bind_text(s, q, 2, kind_name(v->kind));
    bind_text(s, q, 3, v->text);
    bind_text(s, q, 4, v->type);
    bind_text(s, q, 5, v->type_hash);
    if (sqlite3_bind_blob(q, 6, v->program, (int)v->length, SQLITE_STATIC) != SQLITE_OK)
        invalid_store(s);
    bind_id(s, q, 7, v->independent);
    bind_text(s, q, 8, seal);
    done_row(s, q);
    for (i = 0; i < m->count; ++i) {
        q = statement(s, "INSERT INTO deps(owner,slot,dep) VALUES(?,?,?)");
        bind_text(s, q, 1, v->hash);
        bind_id(s, q, 2, (int)i + 1);
        bind_text(s, q, 3, m->uses[i].version->hash);
        done_row(s, q);
    }
}

Member *stored_module(Session *s, Token token)
{
    const char *module = save_text(s, token.text);
    Member *list = NULL;
    sqlite3_stmt *q;
    Source *src;
    if (!s->db)
        missing(s, token.at);
    for (src = s->sources; src; src = src->next)
        if (src->visiting && !strcmp(module, src->module))
            cycle(s, token.at);
    for (src = s->db->imports; src; src = src->next)
        if (!strcmp(module, src->module))
            return src->members;
    q = statement(s, "SELECT 1 FROM modules WHERE module=?");
    bind_text(s, q, 1, module);
    if (!step_row(s, q))
        missing(s, token.at);
    done_row(s, q);
    q = statement(s, "SELECT id,name,hash FROM names WHERE module=? ORDER BY name");
    bind_text(s, q, 1, module);
    while (step_row(s, q)) {
        Member *m;
        if (++s->members > MEMBER_BOUND)
            limit(s);
        m = reserve(s, sizeof(*m));
        m->id = column_id(s, q, 0);
        m->module = module;
        m->name = column_text(s, q, 1);
        if (!is_name(m->name, 0))
            invalid_store(s);
        m->full = qualified(s, module, m->name);
        m->version = stored_version(s, column_text(s, q, 2));
        if (!m->version)
            invalid_store(s);
        m->next = list;
        list = m;
    }
    sqlite3_finalize(q);
    src = reserve(s, sizeof(*src));
    src->module = module;
    src->members = list;
    src->next = s->db->imports;
    s->db->imports = src;
    return list;
}

void register_module(Session *s, Source *src)
{
    Source *other;
    sqlite3_stmt *q;
    if (!is_name(src->module, 1))
        bad_name(s);
    for (other = s->sources; other; other = other->next)
        if (other != src && !strcmp(src->module, other->module))
            ambiguous(s, s->at);
    q = statement(s, "INSERT OR IGNORE INTO modules(module) VALUES(?)");
    bind_text(s, q, 1, src->module);
    done_row(s, q);
}
