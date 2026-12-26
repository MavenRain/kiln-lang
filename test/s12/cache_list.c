/* The inventory of a session. An entry is in the list only when a lookup
   with its own record returns that same entry. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include "../../src/runtime.h"
#include "../files.h"

#include <stddef.h>
#include <sys/wait.h>

enum { RECORD_BYTES = 8192, GUARD = 64, MANY = CACHE_LIST + 2, LINK_BYTES = 204 };

typedef struct {
    unsigned char bytes[RECORD_BYTES];
    unsigned size;
} Saved;

/* A write past the list changes the guard. */
typedef struct {
    CacheList list;
    unsigned char guard[GUARD];
} Guarded;

static const char *base;
static BuildTree tree;
static BuildRule rule;
static Guarded box;
static volatile sig_atomic_t stop;
static unsigned checks, failures;
static char why[160];

/* A null reason is a pass. */
static void report(const char *name, const char *reason)
{
    ++checks;
    if (!reason) {
        printf("ok %s\n", name);
        return;
    }
    ++failures;
    printf("FAIL %s: %s\n", name, reason);
}

static void new_tree(void)
{
    tree_close(&tree);
    NEED(!close(test_tree(base)));
    NEED(tree_open(&tree, workspace, TREE_BUILD) == FS_OK);
}

static void new_rule(void)
{
    memset(&rule, 0, sizeof(rule));
    rule.cmd.tool.deterministic = 1;
    strcpy(rule.cmd.tool.path, "/tools/cc");
    rule.cmd.cwd = path_of("obj/work", 0);
    sha3_256(rule.cmd.tool.digest.hex, "cc", 2);
    rule.count = 2;
    rule.outputs[0] = path_of("obj/0", 0);
    rule.outputs[1] = path_of("obj/1", 0);
}

/* The two outputs have different bytes, so a wrong order is visible. */
static void install(ActionRecord *row, const char *text, int reusable)
{
    ActionJob job = {0};
    unsigned i;
    NEED(key_finish(row));
    job.fd = tree.root;
    for (i = 0; i < row->count; ++i) {
        char path[80], data[80];
        snprintf(path, sizeof(path), "out/output/obj/%u", i);
        snprintf(data, sizeof(data), "%s, output %u", text, i);
        NEED(fs_store(tree.root, path, data, strlen(data)) == FS_OK);
        sha3_256(row->outputs[i].digest.hex, data, strlen(data));
    }
    NEED(cache_upload(&tree, &job, row) == FS_OK);
    NEED(cache_install(&tree, row, reusable, NULL, NULL) == FS_OK);
    NEED(faccessat(tree.state, "committed", F_OK, 0) && errno == ENOENT);
}

/* The time limit is a part of the key. */
static void plain(ActionRecord *row, unsigned seconds, int reusable)
{
    char text[32];
    new_rule();
    rule.cmd.seconds = seconds;
    key_fields(&rule, row);
    snprintf(text, sizeof(text), "plain %u", seconds);
    install(row, text, reusable);
}

/* The found bits change the key, but not the snapshot. */
static void discovered(ActionRecord *row, unsigned bits, const char *text)
{
    unsigned i;
    new_rule();
    rule.cmd.seconds = 1;
    rule.cmd.argc = 2;
    rule.cmd.args[0].kind = rule.cmd.args[1].kind = ARG_DISCOVER;
    rule.cmd.args[0].loc = path_of("src/a.h", 1);
    rule.cmd.args[1].loc = path_of("src/b.h", 1);
    key_fields(&rule, row);
    NEED(row->inputs == 2 && row->candidates == 3);
    row->available = 3;
    for (i = 0; i < 2; ++i)
        sha3_256(row->reads[i].digest.hex, i ? "b" : "a", 1);
    row->found = bits;
    install(row, text, 1);
}

static void name_of(char path[FS_PATH], const char *folder, const char *name)
{
    snprintf(path, FS_PATH, "%s/%s", folder, name);
}

static void keep(const char *path, Saved *file)
{
    NEED(fs_read(tree.state, path, file->bytes, RECORD_BYTES, &file->size) == FS_OK);
    NEED(file->size);
}

static void put(const char *path, const Saved *file)
{
    put_bytes(tree.state, path, file->bytes, file->size);
}

static void damage(const char *path, const Saved *file)
{
    Saved changed = *file;
    changed.bytes[changed.size / 2] ^= 1;
    put(path, &changed);
}

static void drop(const char *path)
{
    NEED(!unlinkat(tree.state, path, 0));
}

/* Fill the list first. An old value must not look like a result. */
static FsCode take(volatile sig_atomic_t *flag)
{
    memset(&box.list, 0xa5, sizeof(box.list));
    memset(box.guard, 0x5a, sizeof(box.guard));
    return cache_list(&tree, flag, &box.list);
}

static const char *guarded(void)
{
    unsigned i;
    for (i = 0; i < GUARD; ++i)
        if (box.guard[i] != 0x5a)
            return "the guard after the list is changed";
    return NULL;
}

static const char *counted(FsCode code, unsigned count)
{
    if (code != FS_OK) {
        snprintf(why, sizeof(why), "the code is %s", fs_case(code));
        return why;
    }
    if (box.list.count != count) {
        snprintf(why, sizeof(why), "count %u, expected %u", box.list.count, count);
        return why;
    }
    return guarded();
}

static int same(const CacheEntry *e, const ActionRecord *row)
{
    unsigned i;
    if (strcmp(e->key.hex, row->key.hex) || strcmp(e->snapshot.hex, row->snapshot.hex) ||
        e->count != row->count)
        return 0;
    for (i = 0; i < row->count; ++i)
        if (strcmp(e->output[i].hex, row->outputs[i].digest.hex))
            return 0;
    return 1;
}

static const char *exactly(volatile sig_atomic_t *flag, const ActionRecord *const *rows,
                           unsigned n)
{
    const char *reason = counted(take(flag), n);
    unsigned i, j;
    NEED(n <= CACHE_LIST);
    for (i = 0; i < n && !reason; ++i) {
        unsigned seen = 0;
        for (j = 0; j < n; ++j)
            seen += same(&box.list.entry[j], rows[i]) != 0;
        if (seen != 1) {
            snprintf(why, sizeof(why), "record %u is there %u times", i, seen);
            reason = why;
        }
    }
    return reason;
}

/* Above the limit, the array has CACHE_LIST different records and the
   count is one more. */
static const char *above(const ActionRecord *rows, unsigned n)
{
    const char *reason = counted(take(NULL), CACHE_LIST + 1);
    unsigned i, j, total = 0;
    if (reason)
        return reason;
    for (i = 0; i < n; ++i) {
        unsigned seen = 0;
        for (j = 0; j < CACHE_LIST; ++j)
            seen += same(&box.list.entry[j], &rows[i]) != 0;
        if (seen > 1)
            return "one record is there two times";
        total += seen;
    }
    return total == CACHE_LIST ? NULL : "an entry is not one of the records";
}

static void empty_trees(void)
{
    int state;
    new_tree();
    NEED(faccessat(tree.state, "actions", F_OK, 0) && errno == ENOENT);
    report("C1 no actions folder", exactly(NULL, NULL, 0));
    NEED(!mkdirat(tree.state, "actions", 0700));
    report("C1 empty actions folder", exactly(NULL, NULL, 0));
    state = tree.state;
    tree.state = -1;
    report("C1 no state folder", exactly(NULL, NULL, 0));
    tree.state = state;
    NEED(!unlinkat(tree.state, "actions", AT_REMOVEDIR));
    put_bytes(tree.state, "actions", "file", 4);
    report("C8 actions is a file", take(NULL) != FS_OK ? NULL : "the code is Value");
}

/* Some volumes ignore case. There, a run finds a record whose file name
   has capitals, so the list must have it. The lookup tells which volume
   this is. Where case counts, the second check has two files. */
static void name_in_capitals(const ActionRecord *const *both, const Saved *record)
{
    static ActionRecord row, hit;
    char path[FS_PATH], other[FS_PATH], name[80];
    unsigned i;
    row = *both[1];
    strcpy(name, row.key.hex);
    for (i = 0; name[i]; ++i)
        if (name[i] >= 'a')
            name[i] = (char)(name[i] - 'a' + 'A');
    NEED(strcmp(name, row.key.hex));
    name_of(path, "actions", row.key.hex);
    name_of(other, "actions", name);
    NEED(!renameat(tree.state, path, tree.state, other));
    report("C4 name in capitals", exactly(NULL, both, cache_find(&tree, &row, &hit) ? 2 : 1));
    put(path, record);
    report("C4 one record with two names", exactly(NULL, both, 2));
    drop(other);
    put(path, record);
}

static void single_entries(void)
{
    static ActionRecord a, b, once;
    static Saved record, file;
    const ActionRecord *both[] = {&a, &b};
    char path[FS_PATH], other[FS_PATH], name[80];
    Digest family;
    FsCode code;
    new_tree();
    plain(&a, 1, 1);
    NEED(a.count == 2 && strcmp(a.outputs[0].digest.hex, a.outputs[1].digest.hex));
    report("C2 one entry with two outputs", exactly(NULL, both, 1));

    plain(&once, 2, 0);
    report("C3 volatile tool", exactly(NULL, both, 1));
    /* The last record has reuse 0. In actions, its name is correct and
       only the lookup can refuse it. */
    key_family(&once, &family);
    name_of(path, "last", family.hex);
    keep(path, &record);
    name_of(path, "actions", once.key.hex);
    put(path, &record);
    report("C3 volatile record in actions", exactly(NULL, both, 1));
    drop(path);

    plain(&b, 3, 1);
    report("C4 two entries before the damage", exactly(NULL, both, 2));
    name_of(path, "actions", b.key.hex);
    keep(path, &record);
    damage(path, &record);
    report("C4 record with one changed byte", exactly(NULL, both, 1));
    put(path, &record);
    strcpy(name, b.key.hex);
    name[0] = name[0] == '0' ? '1' : '0';
    name_of(other, "actions", name);
    put(other, &record);
    report("C4 record below another key", exactly(NULL, both, 2));
    drop(other);
    name[0] = 'g';
    name_of(other, "actions", name);
    put(other, &record);
    put("actions/README", &record);
    snprintf(name, sizeof(name), "%s0", b.key.hex);
    name_of(path, "actions", name);
    put(path, &record);
    report("C4 names that are not 64 digits", exactly(NULL, both, 2));
    drop(other);
    drop("actions/README");
    drop(path);
    name_in_capitals(both, &record);

    name_of(path, "content", b.outputs[1].digest.hex);
    keep(path, &file);
    drop(path);
    report("C5 absent content", exactly(NULL, both, 1));
    put(path, &file);
    report("C5 content is back after absence", exactly(NULL, both, 2));
    damage(path, &file);
    report("C5 changed content", exactly(NULL, both, 1));
    put(path, &file);
    report("C5 content is back after change", exactly(NULL, both, 2));

    NEED(!fchmodat(tree.state, "actions", 0, 0));
    code = take(NULL);
    NEED(!fchmodat(tree.state, "actions", 0700, 0));
    report("C8 actions with mode 0", code != FS_OK ? NULL : "the code is Value");
    report("C8 mode is back", exactly(NULL, both, 2));

    stop = 1;
    report("C9 stop is set", exactly(&stop, NULL, 0));
    stop = 0;
    report("C9 stop is not set", exactly(&stop, both, 2));
}

static const char *recovery(const char *journal, const ActionRecord *const *rows, unsigned n)
{
    FsCode code = cache_recover(&tree);
    if (code == FS_OK)
        code = cache_recover(&tree);
    if (code != FS_OK) {
        snprintf(why, sizeof(why), "the code is %s", fs_case(code));
        return why;
    }
    if (!faccessat(tree.state, journal, F_OK, 0) || errno != ENOENT)
        return "the journal is still there";
    return exactly(NULL, rows, n);
}

/* A record has the form of the journal. With the name committed, and not in
   actions, it is a commit that a kill cut. The recovery must put it back. */
static const char *recovered(const ActionRecord *const *both, const char *path,
                             const Saved *record)
{
    drop(path);
    put("committed", record);
    return recovery("committed", both, 2);
}

/* The process ends after the first output and before the commit. */
static void cut(unsigned step)
{
    _exit(step != 1);
}

/* The outputs in the tree are those of the first record. The recovery must
   put them back, and the second record stays absent. */
static const char *undone(const ActionRecord *const *both, const char *path)
{
    const char *reason;
    int status;
    pid_t child;
    drop(path);
    child = fork();
    NEED(child >= 0);
    if (!child) {
        cache_install(&tree, both[1], 1, NULL, cut);
        _exit(1);
    }
    NEED(waitpid(child, &status, 0) == child);
    NEED(WIFEXITED(status) && !WEXITSTATUS(status));
    NEED(!faccessat(tree.state, "pending", F_OK, 0));
    exact_file(tree.root, "output/obj/0", "plain 2, output 0", 17);
    reason = recovery("pending", both, 1);
    if (!reason)
        exact_file(tree.root, "output/obj/0", "plain 1, output 0", 17);
    return reason;
}

static const char *untouched(const char *path, const Saved *file, unsigned mode)
{
    static Saved now;
    struct stat st;
    if (fstatat(tree.state, path, &st, AT_SYMLINK_NOFOLLOW) ||
        fs_read(tree.state, path, now.bytes, RECORD_BYTES, &now.size) != FS_OK)
        return "the file cannot be read";
    if (now.size != file->size || memcmp(now.bytes, file->bytes, file->size))
        return "the bytes are changed";
    return (st.st_mode & 07777) == mode ? NULL : "the mode is changed";
}

/* The 32 bytes of 64 hex digits. */
static void raw_digest(unsigned char out[32], const char *text)
{
    unsigned i, byte;
    for (i = 0; i < 32; ++i) {
        NEED(sscanf(text + 2 * i, "%2x", &byte) == 1);
        out[i] = (unsigned char)byte;
    }
}

/* A valid link entry has its own key, a slot below 8 and a right H. The
   binding, the maker and the blinder are fill bytes. */
static void link_entry(Saved *file, const char *key)
{
    Digest sum;
    file->size = LINK_BYTES;
    memset(file->bytes, 0x5a, LINK_BYTES);
    memcpy(file->bytes, "KILNLNK1", 8);
    raw_digest(file->bytes + 8, key);
    memset(file->bytes + 136, 0, 4);
    sha3_256(sum.hex, file->bytes, 172);
    raw_digest(file->bytes + 172, sum.hex);
}

/* The folder of the link entries is not an index. The first file is a valid
   link entry, with a mode that no writer gives. The second one is valid too,
   but no action record has its key. The third one is damaged: only its name,
   length and magic are right. The fourth one is the temporary file of a writer
   that a kill cut before the rename. Then one action at a time has no link
   entry, and last the damaged bytes are at each of the three keys. */
static void links_folder(void)
{
    static ActionRecord a, b;
    static Saved record, entry, lone, broken;
    const ActionRecord *both[] = {&a, &b};
    const char *temp = "links/.kiln~1.0";
    char path[FS_PATH], link[FS_PATH], orphan[FS_PATH], damaged[FS_PATH], name[80];
    new_tree();
    plain(&b, 2, 1);
    plain(&a, 1, 1);
    name_of(path, "actions", b.key.hex);
    keep(path, &record);
    NEED(faccessat(tree.state, "links", F_OK, 0) && errno == ENOENT);
    report("C10 list with no links folder", exactly(NULL, both, 2));
    report("C10 recovery with no links folder", recovered(both, path, &record));
    report("C10 rollback with no links folder", undone(both, path));
    put(path, &record);

    name_of(link, "links", b.key.hex);
    link_entry(&entry, b.key.hex);
    strcpy(name, b.key.hex);
    name[0] = name[0] == '0' ? '1' : '0';
    name_of(orphan, "links", name);
    link_entry(&lone, name);
    name_of(damaged, "links", a.key.hex);
    link_entry(&broken, a.key.hex);
    memset(broken.bytes + 8, 0x5a, LINK_BYTES - 8);
    NEED(!mkdirat(tree.state, "links", 0700));
    put(link, &entry);
    put(orphan, &lone);
    put(damaged, &broken);
    put(temp, &entry);
    NEED(!fchmodat(tree.state, link, 0400, 0));
    report("C10 list with a links folder", exactly(NULL, both, 2));
    report("C10 recovery with a links folder", recovered(both, path, &record));
    report("C10 rollback with a links folder", undone(both, path));
    report("C10 link entry stays", untouched(link, &entry, 0400));
    report("C10 link entry with no action record stays", untouched(orphan, &lone, 0600));
    report("C10 damaged link entry stays", untouched(damaged, &broken, 0600));
    report("C10 temporary file in links stays", untouched(temp, &entry, 0600));
    put(path, &record);

    drop(damaged);
    report("C10 list with one action and no link entry", exactly(NULL, both, 2));
    report("C10 recovery beside an action with no link entry", recovered(both, path, &record));
    put(damaged, &broken);
    drop(link);
    report("C10 recovery of an action with no link entry", recovered(both, path, &record));

    put(orphan, &broken);
    put(link, &broken);
    report("C10 recovery with a damaged link entry", recovered(both, path, &record));
    report("C10 rollback with a damaged link entry", undone(both, path));
    report("C10 damaged entry with no action record stays", untouched(orphan, &broken, 0600));
    report("C10 damaged entry of the journal stays", untouched(link, &broken, 0600));
}

static void one_snapshot(void)
{
    static ActionRecord first, second;
    const ActionRecord *one[] = {&first}, *two[] = {&second};
    char path[FS_PATH], set[FS_PATH];
    new_tree();
    discovered(&first, 1, "first");
    report("C6 one discovery", exactly(NULL, one, 1));
    discovered(&second, 2, "second");
    NEED(!strcmp(first.snapshot.hex, second.snapshot.hex));
    NEED(strcmp(first.key.hex, second.key.hex));
    name_of(path, "actions", first.key.hex);
    NEED(!faccessat(tree.state, path, F_OK, 0));
    name_of(path, "actions", second.key.hex);
    NEED(!faccessat(tree.state, path, F_OK, 0));
    name_of(set, "sets", second.snapshot.hex);
    exact_file(tree.state, set, second.key.hex, 64);
    report("C6 the set names the second record", exactly(NULL, two, 1));
    put_bytes(tree.state, set, first.key.hex, 64);
    report("C6 the set names the first record", exactly(NULL, one, 1));
    drop(set);
    report("C6 no set", exactly(NULL, NULL, 0));
}

static void full_list(void)
{
    static ActionRecord many[MANY];
    const ActionRecord *rows[CACHE_LIST];
    unsigned i;
    NEED(offsetof(Guarded, guard) == sizeof(CacheList));
    new_tree();
    for (i = 0; i < CACHE_LIST; ++i) {
        plain(&many[i], i + 1, 1);
        rows[i] = &many[i];
    }
    report("C7 eight entries", exactly(NULL, rows, CACHE_LIST));
    for (; i < MANY; ++i) {
        plain(&many[i], i + 1, 1);
        report(i == CACHE_LIST ? "C7 nine entries" : "C7 ten entries", above(many, i + 1));
    }
}

int main(int argc, char **argv)
{
    NEED(argc == 2);
    base = argv[1];
    tree.root = tree.state = -1;
    empty_trees();
    single_entries();
    links_folder();
    one_snapshot();
    full_list();
    tree_close(&tree);
    printf("s12 cache list: %u checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}
