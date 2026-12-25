/* Controls for the session tests. No command or proof is needed. */
#include "../air_case.h"
#include "plan.h"
#include <dirent.h>
#include <errno.h>

static int read_fault, close_fault;

static struct dirent *test_read(DIR *dir)
{
    if (!read_fault)
        return readdir(dir);
    errno = EIO;
    return NULL;
}

static int test_close(DIR *dir)
{
    int result = closedir(dir);
    if (!close_fault)
        return result;
    errno = EIO;
    return -1;
}

/* Use the directory checks of the build cases with a fault in one call. */
#define readdir test_read
#define closedir test_close
#define fault harness_fault
#include "edit.h"
#include "entries.h"
#undef fault
#undef closedir
#undef readdir

#define COUNT(a) (sizeof(a)/sizeof((a)[0]))

static unsigned misses;

static void check_case(int ok, const char *what)
{
    if (!ok) {
        ++misses;
        printf("FAIL %s\n", what);
    }
}

static void directory_checks(const char *base)
{
    char path[S12_PATH], why[128];
    Entries entries;
    int i;
    EXPECT(path_join(path, sizeof(path), base, "s12-list.XXXXXX"));
    EXPECT(mkdtemp(path));
    errno = EIO;
    EXPECT(folder_empty(path) && dir_same(path, NULL, 0, why, sizeof(why)));
    for (i = 0; i < 2; ++i) {
        read_fault = i == 0;
        close_fault = i == 1;
        why[0] = harness_fault[0] = 0;
        check_case(!dir_same(path, NULL, 0, why, sizeof(why)) && why[0],
                   i ? "close of record directory" : "read of record directory");
        check_case(folder_count(path) == -1, i ? "close during count" : "read during count");
        check_case(!entries_read(path, ".", &entries) && harness_fault[0],
                   i ? "close of inventory" : "read of inventory");
    }
    read_fault = close_fault = 0;
    EXPECT(!rmdir(path));
}

static void edit_checks(void)
{
    static const char *const bad[] = {
        "XOR 1 01 ; END 1", "END 1 ; XOR 1 01", "CUT 1 1 ; END 1",
        "INS 2 01 ; END 1", "END 1 ; INS 2 01", "ADD 00*0", "INS 0 00*0",
        "CUT 1 1 ; INS 1 62"
    };
    static const char *const reseal[] = {
        "SEAL", "XOR 0 01 ; SEAL ; SEAL", "XOR 1 01 ; SEAL", "SEAL ; XOR 1 01",
        "XOR 0 01 ; XOR 1 01 ; SEAL", "ADD 01 ; SEAL", "SEAL ; INS 2 01"
    };
    const Symbols symbols = {NULL, 0};
    unsigned char data[33] = {'a', 'b'};
    Blob base = {data, 2}, out = {NULL, 0};
    unsigned i;
    for (i = 0; i < COUNT(bad); ++i) {
        harness_fault[0] = 0;
        check_case(!edit_apply(&base, bad[i], &symbols, &out) && harness_fault[0], bad[i]);
        blob_free(&out);
    }
    EXPECT(edit_apply(&base, "XOR 0 01 ; END 1 ; INS 1 63", &symbols, &out));
    EXPECT(out.n == 2 && out.p[0] == ('a' ^ 1) && out.p[1] == 'c');
    blob_free(&out);
    base.n = sizeof(data);
    digest_of(data, 1, data + 1);
    for (i = 0; i < COUNT(reseal); ++i) {
        harness_fault[0] = 0;
        check_case(!edit_apply(&base, reseal[i], &symbols, &out) && harness_fault[0], reseal[i]);
        blob_free(&out);
    }
    EXPECT(edit_apply(&base, "XOR 0 01 ; SEAL", &symbols, &out));
    EXPECT(sealed(&out) && out.p[0] == ('a' ^ 1));
    blob_free(&out);
    EXPECT(edit_apply(&base, "INS 1 41 ; SEAL", &symbols, &out));
    EXPECT(sealed(&out) && out.n == 34 && out.p[1] == 'A');
    blob_free(&out);
}

/* A plan that decodes but needs more than the S9 row limit. */
static void plan_checks(void)
{
    static AirWitness w;
    static AirStatement s;
    unsigned char bytes[AIR_PUBLIC_CAP];
    AirShape shape;
    const char *error;
    size_t n;
    unsigned i, j;
    example(&w, &s.options, 1);
    s.options.mode = AIR_DIGEST;
    s.graph = w.graph;
    EXPECT(air_encode(&s, bytes, sizeof(bytes), &n) == AIR_OK);
    EXPECT(!s9_check(bytes, n));
    s.graph.capacity = s.graph.count = BUILD_SLOTS;
    for (i = 0; i < BUILD_SLOTS; ++i) {
        BuildRule *r = &s.graph.rule[i];
        *r = w.graph.rule[0];
        r->count = BUILD_OUTPUTS;
        r->cmd.argc = r->count + 1;
        for (j = 0; j < r->count; ++j) {
            snprintf(r->outputs[j].path, sizeof(r->outputs[j].path), "obj/%u/%u", i, j);
            r->cmd.args[j+1].kind = ARG_WRITE;
            r->cmd.args[j+1].loc = r->outputs[j];
        }
        s.options.step[i].decision = AIR_RUN;
    }
    EXPECT(air_encode(&s, bytes, sizeof(bytes), &n) == AIR_OK);
    EXPECT(air_decode(bytes, n, &s) == AIR_OK && air_shape(&s, &shape) == AIR_LIMIT);
    error = s9_check(bytes, n);
    check_case(error && !strcmp(error, air_error(AIR_LIMIT)), "S9 row limit");
}

int main(int argc, char **argv)
{
    EXPECT(argc == 2);
    directory_checks(argv[1]);
    edit_checks();
    plan_checks();
    printf("s12 fixtures: %s (%u failed)\n", misses ? "FAIL" : "ok", misses);
    return misses != 0;
}
