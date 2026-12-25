/* S12 U3a: link tags in the relation, and the session transcript.
   This test is older than the code. Its numbers come from the contract
   (SESSION.md) or from the S9 tests. Every blinder here is a fixed test
   value. Never use one outside this test. */
#include "../air_case.h"

static AirWitness w;
static AirOptions o;
static AirStatement s;
static AirReceipt receipt;
static AirCircuit *c, *old;
static AirMain *rows;
static AirLookup *lookups;
static AirTraceWork work;
static AirFault where;
static AirTags tags;
static AirBlinders links;
static unsigned slot[BUILD_SLOTS], base, checks, failures;
static char label[128];
static const ZkE pole = {{3}, {1}};
static const char *const kind[] = {
    "padding", "blinders", "cache entry", "input", "absorb", "file block",
    "round", "digest", "distinct", "compare", "event"
};

static int expect(int ok, const char *text)
{
    ++checks;
    failures += !ok;
    if (!ok)
        printf("FAILED: %s\n", text);
    return ok;
}

static int finish(void)
{
    printf("s12 air session: %s (%u checks, %u failures)\n",
           failures ? "FAILED" : "ok", checks, failures);
    return failures != 0;
}

/* The later checks have no meaning after this failure. */
static void must(int ok, const char *text)
{
    if (!expect(ok, text))
        exit(finish());
}

/* Rows of the contract: S9, then the blinders, then one hash for each tag. */
static unsigned blind_row(unsigned i) { return base + i/4; }
static unsigned hash_row(unsigned i) { return base + (tags.count+3)/4 + 26*i; }
static unsigned tag_row(unsigned i) { return hash_row(i) + 25; }

static int cells(const ZkFp *x, const ZkDigest *d)
{
    unsigned i, bad = 0;
    for (i = 0; i < 256; ++i)
        bad += x[i].v != ((d->bytes[i/8] >> (i%8)) & 1u);
    return !bad;
}

static void own_tag(const char *text, const ZkDigest *l, const ZkDigest *b, ZkDigest *out)
{
    unsigned char m[68];
    memcpy(m, text, 4);
    memcpy(m+4, l->bytes, 32);
    memcpy(m+36, b->bytes, 32);
    *out = zk_raw_hash(m, (ZkLength){sizeof(m)});
}

/* n actions that read one source. With a twin, slot 1 repeats slot 0. */
static void fan(unsigned n, int twin)
{
    BuildGraph *g = &w.graph;
    char *v = w.visits;
    unsigned i;
    example(&w, &o, 1);
    memset(o.step, 0, sizeof(o.step));
    memset(w.visits, 0, sizeof(w.visits));
    g->workers = g->worker_cap = g->count = g->capacity = n;
    for (i = 0; i < n; ++i) {
        BuildRule *rule = g->rule+i;
        *rule = g->rule[0];
        snprintf(rule->outputs->path, sizeof(rule->outputs->path), "obj/%u", i);
        rule->cmd.args[1].loc = rule->outputs[0];
        o.step[i].decision = twin && i == 1 ? AIR_SKIP : AIR_RUN;
    }
    if (twin)
        g->rule[1] = g->rule[0];
    for (i = 0; i < 2*n; ++i)
        if (!twin || i%n != 1) {
            *v++ = i < n ? '+' : '-';
            *v++ = '0' + i%n;
        }
}

/* A session statement has mode 0: each file is its digest. */
static void digests(unsigned n)
{
    unsigned i;
    o.mode = AIR_DIGEST;
    for (i = 0; i < n; ++i) {
        ZkDigest d = zk_raw_hash(w.file[i].bytes, (ZkLength){w.file[i].n});
        memcpy(w.file[i].bytes, d.bytes, 32);
        w.file[i].n = 32;
    }
}

/* Compile S9 first. Its row count is the start of the new rows. */
static void prepare(void)
{
    unsigned i, j;
    must(air_commit(&w, &o, &s, &receipt) == AIR_OK, "setup: air_commit");
    must(air_compile(&s, old) == AIR_OK, "setup: air_compile");
    base = old->shape.used;
    tags.count = 0;
    for (i = 0; i < old->public.graph.count; ++i)
        if (old->public.graph.key[i] == i)
            slot[tags.count++] = i;
    links.count = tags.count;
    for (i = 0; i < tags.count; ++i) {
        for (j = 0; j < 32; ++j)
            links.blind[i].bytes[j] = (unsigned char)(29*j + 71*i + 5);
        air_link_tag(&links.blind[i], &receipt.binding[slot[i]], &tags.tag[i]);
    }
}

static void trace(const AirTags *t, const AirBlinders *l)
{
    must(air_compile_session(&s, t, c) == AIR_OK, "setup: air_compile_session");
    must(air_trace_session(c, &w, l, rows, &work) == AIR_OK, "setup: air_trace_session");
}

static AirError judge(void)
{
    AirError e;
    memset(&where, 0, sizeof(where));
    e = air_lookup(c, rows, pole, lookups, &where);
    return e ? e : air_audit(c, rows, lookups, pole, &where);
}

static void accept(const char *text)
{
    AirError e;
    trace(&tags, &links);
    e = judge();
    if (!expect(e == AIR_OK, text))
        printf("  %s, row %u, identity %u\n", air_error(e), where.row, where.identity);
}

static void must_refuse(const AirTags *t, const AirBlinders *l, unsigned row, const char *text)
{
    AirError e;
    trace(t, l);
    e = judge();
    expect(e == AIR_CONSTRAINT && where.row == row && where.identity, text);
    printf("  %s: %s, row %u (%s), identity %u\n", text, air_error(e), where.row,
           kind[c->row[where.row%AIR_ROWS_MAX].op], where.identity);
}

static const char *name(const char *text, unsigned i)
{
    snprintf(label, sizeof(label), "%s %u", text, i);
    return label;
}

/* The S9 rows keep their recipe. Only the number of readers can change. */
static int same_rows(const AirCircuit *a, const AirCircuit *b, unsigned n)
{
    unsigned i, j, bad = 0;
    for (i = 0; i < n; ++i) {
        const AirRow *x = &a->row[i], *y = &b->row[i];
        bad += x->op != y->op || x->arg != y->arg || x->offset != y->offset ||
               x->first != y->first || x->last != y->last ||
               x->eligible != y->eligible || x->hit != y->hit;
        for (j = 0; j < AIR_PORTS; ++j) {
            const AirPort *p = &x->port[j], *q = &y->port[j];
            bad += p->fixed != q->fixed || p->value != q->value || p->secret != q->secret ||
                   (p->weight == 1) != (q->weight == 1) || (p->weight == 1 && p->id != q->id);
        }
    }
    return !bad;
}

static void grows(unsigned count, unsigned added)
{
    unsigned used, m = AIR_ROWS_MIN;
    AirError e, want;
    prepare();
    used = base+added;
    while (m < used)
        m *= 2;
    want = used > AIR_ROWS_MAX ? AIR_LIMIT : AIR_OK;
    e = air_compile_session(&s, &tags, c);
    printf("  c %u: %u S9 rows, %u with tags, %s\n", tags.count, base, used, air_error(want));
    expect(tags.count == count && e == want, name("2: result for c =", count));
    expect(e || (c->shape.used == used && c->shape.m == m && same_rows(old, c, base)),
          name("2: rows for c =", count));
}

static void shapes(void)
{
    AirShape shape;
    AirTags t;
    unsigned i;
    static const unsigned wrong[] = {0, 3, 5, BUILD_SLOTS+1};
    example(&w, &o, 1);
    prepare();
    expect(base == 1127 && old->shape.m == 2048, "1: S9 diamond has 1127 rows, 2048 padded");
    expect(air_shape(&s, &shape) == AIR_OK && shape.used == 1127, "1: air_shape gives 1127");
    expect(air_compile_session(&s, NULL, c) == AIR_OK && c->shape.used == 1127 &&
          same_rows(old, c, 1127), "1: no tags gives the S9 rows");
    expect(AIR_LINK_BLINDS == 4 && AIR_LINK_BYTES == 68 && AIR_LINK_ROWS == 26,
          "2: the constants are those of the contract");
    must(air_compile_session(&s, &tags, c) == AIR_OK, "2: the diamond compiles with 4 tags");
    expect(c->shape.used == 1232 && c->shape.m == 2048, "2: diamond has 1232 rows, 2048 padded");
    expect(c->shape.bytes == old->shape.bytes, "2: equal padded rows give an equal proof length");
    for (i = 0; i < sizeof(wrong)/sizeof(*wrong); ++i) {
        t = tags;
        t.count = wrong[i];
        expect(air_compile_session(&s, &t, c) == AIR_PLAN, name("2: refuse for 4 actions c =", wrong[i]));
    }
    digests(6);
    grows(4, 105);
    expect(base == 1127, "2: S9 diamond with mode 0 has 1127 rows");
    example(&w, &o, 0);
    grows(0, 0);
    fan(1, 0);
    digests(2);
    grows(1, 27);
    fan(6, 1);
    digests(6);
    grows(5, 132);
    fan(8, 0);
    digests(9);
    grows(8, 210);
}

static void load(const char *dir, const char *file, unsigned char *out, size_t n)
{
    char path[512];
    FILE *f;
    snprintf(path, sizeof(path), "%s/%s", dir, file);
    f = fopen(path, "rb");
    must(f != NULL, path);
    must(fread(out, 1, n, f) == n && fgetc(f) == EOF, path);
    fclose(f);
}

/* Offsets: A.bin has c at 558 and the tags at 562 and 594. The link entry
   has B at 40 and the blinder at 140. */
static void known_tags(const char *dir)
{
    unsigned char a[662], entry[204];
    ZkDigest l, b, t;
    load(dir, "A.bin", a, sizeof(a));
    load(dir, "A.slot0.link.bin", entry, sizeof(entry));
    expect(zk_read(a+558) == 2 && !memcmp(entry, "KILNLNK1", 8), "3: the fixtures have their layout");
    memcpy(b.bytes, entry+40, 32);
    memcpy(l.bytes, entry+140, 32);
    air_link_tag(&l, &b, &t);
    expect(!memcmp(t.bytes, a+562, 32), "3: tag of slot 0 from the link entry");
    memset(l.bytes, 0x55, 32);
    memset(b.bytes, 0xb1, 32);
    air_link_tag(&l, &b, &t);
    expect(!memcmp(t.bytes, a+594, 32), "3: tag of slot 1");
    own_tag("K12T", &l, &b, &t);
    expect(!memcmp(t.bytes, a+594, 32), "3: the hash of this test gives the same tag");
}

static void honest(void)
{
    unsigned i, k, bad = 0;
    accept("4: true trace and true tags pass");
    for (i = 0; i < tags.count; ++i) {
        const AirRow *a = &c->row[hash_row(i)], *d = &c->row[tag_row(i)];
        unsigned l = 1+AIR_PORTS*blind_row(i)+32*(i%4), b = 1+AIR_PORTS*c->binding[slot[i]];
        bad += c->row[blind_row(i)].op != AIR_RANDOM || a->op != AIR_ABSORB || d->op != AIR_RESULT;
        for (k = 0; k < 32; ++k)
            bad += a->port[4+k].id != l+k || a->port[36+k].id != b+k ||
                   !d->port[k].fixed || d->port[k].value != tags.tag[i].bytes[k];
        expect(cells(rows[tag_row(i)].x, &tags.tag[i]), name("4: digest cells of tag", i));
    }
    expect(!bad, "4: each hash reads its blinder and its binding, and has its public tag");
}

/* The prover hashes the binding of another slot and gives the tag of that
   hash. Only the lookup can see that the bytes have a wrong source. */
static void forged(unsigned i)
{
    AirTags t = tags;
    AirPort saved[32], *p;
    unsigned k, other = slot[(i+1)%tags.count];
    AirError e;
    air_link_tag(&links.blind[i], &receipt.binding[other], &t.tag[i]);
    must(air_compile_session(&s, &t, c) == AIR_OK, "5: compile for a forged binding");
    p = c->row[hash_row(i)].port+36;
    memcpy(saved, p, sizeof(saved));
    for (k = 0; k < 32; ++k)
        p[k].id = 1+AIR_PORTS*c->binding[other]+k;
    must(air_trace_session(c, &w, &links, rows, &work) == AIR_OK, "5: trace for a forged binding");
    memcpy(p, saved, sizeof(saved));
    expect(cells(rows[tag_row(i)].x, &t.tag[i]), name("5: the forged hash is complete, tag", i));
    e = judge();
    expect(e == AIR_BALANCE, name("5: forged binding in the trace, tag", i));
    printf("  %s: %s (lookup)\n", label, air_error(e));
}

static void flipped_cell(unsigned i)
{
    ZkFp *x = &rows[blind_row(i)].x[256*(i%4) + 37*i + 3];
    AirError e;
    trace(&tags, &links);
    must(judge() == AIR_OK, "5: unchanged blinder cells pass");
    x->v ^= 1;
    e = air_audit(c, rows, lookups, pole, &where);
    expect(e == AIR_CONSTRAINT && where.row == blind_row(i), name("5: blinder cell, old lookup, blinder", i));
    printf("  %s: row %u (%s), identity %u\n", label, where.row,
           kind[c->row[where.row%AIR_ROWS_MAX].op], where.identity);
    e = judge();
    expect(e == AIR_BALANCE, name("5: blinder cell, new lookup, blinder", i));
    printf("  %s: %s (lookup)\n", label, air_error(e));
}

/* One change in each case. The unchanged input passes before each group. */
static void lies(unsigned from)
{
    unsigned i, n = tags.count;
    AirTags t;
    AirBlinders l;
    accept("5: unchanged, before the tag bits");
    for (i = from; i < n; ++i) {
        t = tags;
        t.tag[i].bytes[(7*i+3)%32] ^= 1u << (i%8);
        must_refuse(&t, &links, tag_row(i), name("5: one bit of tag", i));
    }
    accept("5: unchanged, before the exchanges");
    for (i = from; i < n; ++i) {
        unsigned j = (i+1)%n;
        t = tags;
        t.tag[i] = tags.tag[j];
        t.tag[j] = tags.tag[i];
        expect(memcmp(&t, &tags, sizeof(t)) != 0, "5: the two tags are different");
        must_refuse(&t, &links, tag_row(i < j ? i : j), name("5: exchange with the next, tag", i));
    }
    for (i = from; i < n; ++i)
        flipped_cell(i);
    accept("5: unchanged, before the private blinders");
    for (i = from; i < n; ++i) {
        l = links;
        l.blind[i].bytes[(5*i+1)%32] ^= 1u << (i%8);
        must_refuse(&tags, &l, tag_row(i), name("5: one bit of blinder", i));
    }
    accept("5: unchanged, before the bindings");
    for (i = from; i < n; ++i) {
        t = tags;
        air_link_tag(&links.blind[i], &receipt.binding[slot[(i+1)%n]], &t.tag[i]);
        must_refuse(&t, &links, tag_row(i), name("5: another binding, tag", i));
        forged(i);
    }
    accept("5: unchanged, before the text K12U");
    for (i = from; i < n; ++i) {
        t = tags;
        own_tag("K12T", &links.blind[i], &receipt.binding[slot[i]], &t.tag[i]);
        expect(!memcmp(&t, &tags, sizeof(t)), "5: K12T in this test gives the true tag");
        own_tag("K12U", &links.blind[i], &receipt.binding[slot[i]], &t.tag[i]);
        must_refuse(&t, &links, tag_row(i), name("5: text K12U, tag", i));
    }
}

/* Five blinders: the last row has one blinder and three free places. The
   contract gives no value for a free place. It gives the bytes of each
   message, so no message can read one. The rest is printed, not checked. */
static void free_cells(void)
{
    unsigned i, j, row = blind_row(4), first = 1+AIR_PORTS*row+32, readers = 0, set = 0;
    accept("6: five tags pass");
    expect(cells(rows[row].x, &links.blind[4]), "6: the last row has blinder 4 in cells 0 to 255");
    for (i = 0; i < c->shape.used; ++i)
        for (j = 0; j < AIR_PORTS; ++j)
            readers += c->row[i].port[j].weight == 1 && c->row[i].port[j].id - first < 96;
    expect(!readers, "6: no message reads a free place");
    for (i = 256; i < 1024; ++i)
        set += rows[row].x[i].v != 0;
    rows[row].x[256].v ^= 1;
    printf("  free cells: %u of 768 are not zero; after a change of one: %s\n",
           set, air_error(judge()));
}

/* This is AIR.md, written again: K9F1, tag, tree, n, index, height, length. */
static void own_frame(unsigned tag, unsigned n, const void *a, const void *b, const void *d,
                      ZkDigest *out)
{
    unsigned char m[124] = {0};
    memcpy(m, "K9F1", 4);
    zk_word(m+4, tag);
    zk_word(m+12, n);
    zk_word(m+24, 96);
    memcpy(m+28, a, 32);
    memcpy(m+60, b, 32);
    memcpy(m+92, d, 32);
    *out = zk_raw_hash(m, (ZkLength){sizeof(m)});
}

static void start(const AirShape *shape, const AirSessionDigest *id, const ZkDigest *root,
                  AirTranscript *t, ZkE *coin)
{
    unsigned char header[32];
    AirTranscript next;
    air_session_header(header, shape);
    air_session_begin(shape, header, id, root, t);
    next = *t;
    must(air_coin(&next, AIR_POLE, 0, coin), "7: first challenge");
}

static void transcript(void)
{
    unsigned char h1[32], h2[32];
    AirShape shape;
    AirSessionDigest id, other;
    AirTranscript s9, one, two;
    ZkDigest claim, root, want;
    ZkE a, b;
    unsigned i, equal = 0;
    must(air_size(1127, &shape) == AIR_OK, "7: shape");
    for (i = 0; i < 32; ++i) {
        claim.bytes[i] = (unsigned char)(3*i+1);
        root.bytes[i] = (unsigned char)(200-5*i);
    }
    id.digest = claim;
    air_header(h1, &shape);
    air_session_header(h2, &shape);
    expect(!memcmp(h1, "KILNSTK1", 8), "7: S9 magic");
    expect(!memcmp(h2, "KILNSTK2", 8), "7: session magic");
    expect(!memcmp(h1+8, h2+8, 24), "7: the other header words are equal");
    s9 = air_begin(&shape, h1, claim, root);
    own_frame(3, shape.n, claim.bytes, h1, root.bytes, &want);
    expect(s9.n == shape.n && !memcmp(&s9.state, &want, 32), "7: S9 starts with frame tag 3");
    start(&shape, &id, &root, &one, &a);
    own_frame(8, shape.n, claim.bytes, h2, root.bytes, &want);
    expect(one.n == shape.n && !memcmp(&one.state, &want, 32), "7: a session starts with frame tag 8");
    start(&shape, &id, &root, &two, &b);
    expect(!memcmp(&one.state, &two.state, 32) && zk_equal(a, b), "7: equal input, equal challenge");
    for (i = 0; i < 256; ++i) {
        other = id;
        other.digest.bytes[i/8] ^= 1u << (i%8);
        start(&shape, &other, &root, &two, &b);
        equal += zk_equal(a, b);
    }
    expect(!equal, "7: each bit of the session digest changes the first challenge");
    root.bytes[31] ^= 128;
    start(&shape, &id, &root, &two, &b);
    expect(!zk_equal(a, b), "7: the main root changes the first challenge");
}

int main(int argc, char **argv)
{
    c = malloc(sizeof(*c));
    old = malloc(sizeof(*old));
    rows = malloc(AIR_ROWS_MAX*sizeof(*rows));
    lookups = malloc(AIR_ROWS_MAX*sizeof(*lookups));
    must(c && old && rows && lookups, "setup: memory");
    known_tags(argc > 1 ? argv[1] : "test/s12");
    transcript();
    shapes();
    example(&w, &o, 1);
    prepare();
    honest();
    lies(0);
    fan(6, 1);
    digests(6);
    prepare();
    must(tags.count == 5 && slot[1] == 2, "4: five tags in slots 0, 2, 3, 4 and 5");
    honest();
    lies(4);
    free_cells();
    free(lookups);
    free(rows);
    free(old);
    free(c);
    return finish();
}
