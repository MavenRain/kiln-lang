/* Run the installed interface against files. No command shell is involved. */
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define CLI "build/langc"
#define OUT "build/gate.out"
#define ERR "build/gate.err"
#define FIRST "build/first.kiln"
#define SECOND "build/second.kiln"
#define SCRATCH "build/input.tmp"

static unsigned valid, invalid, differences;
static unsigned failures;
typedef struct {
    unsigned passed, refused, laws, prefix_laws, syntax, tests, prefix_tests;
} Results;
static Results s2, s3, s4, s5, s6, s7, s9;
static const char *fixture;

static void fail(const char *reason, const char *detail)
{
    fprintf(stderr, "gate: %s: %s (%s)\n", fixture, reason, detail);
    exit(1);
}

static FILE *open_file(const char *path, const char *mode)
{
    FILE *file = fopen(path, mode);
    if (!file)
        fail(strerror(errno), path);
    return file;
}

static void finish(FILE *file)
{
    if (ferror(file) || fclose(file))
        fail("file error", strerror(errno));
}

static int same(const char *left, const char *right)
{
    FILE *a = open_file(left, "rb");
    FILE *b = open_file(right, "rb");
    int x, y;
    do {
        x = fgetc(a);
        y = fgetc(b);
    } while (x == y && x != EOF);
    finish(a);
    finish(b);
    return x == y;
}

static void compare(const char *actual, const char *expected)
{
    if (!same(actual, expected))
        fail(actual, expected);
}

static int run(int status, const char *output, const char *verb,
               const char *flag, const char *path)
{
    int result;
    pid_t pid = fork();
    if (pid < 0)
        fail("fork", strerror(errno));
    if (pid == 0) {
        if (!freopen(output, "wb", stdout) || !freopen(ERR, "wb", stderr))
            _exit(126);
        if (!strcmp(verb, "check") || !strcmp(verb, "plan"))
            execl(CLI, CLI, "--db", ":memory:", verb, flag, path, (char *)NULL);
        else if (flag)
            execl(CLI, CLI, verb, flag, path, (char *)NULL);
        else
            execl(CLI, CLI, verb, path, (char *)NULL);
        _exit(127);
    }
    while (waitpid(pid, &result, 0) < 0) {
        if (errno != EINTR)
            fail("waitpid", strerror(errno));
    }
    if (!WIFEXITED(result))
        fail("abnormal exit", verb);
    if (status >= 0 && WEXITSTATUS(result) != status) {
        fprintf(stderr, "expected exit %d, got %d\n", status, WEXITSTATUS(result));
        fail("unexpected exit", verb);
    }
    return WEXITSTATUS(result);
}

/* The fixture fixes both reports. Messages and hints are plain ASCII
   strings with no JSON escapes. Read the expectation, never the
   compiler's JSON, to build the line for standard error. */
static void compare_diagnostic(const char *expected)
{
    FILE *in = open_file(expected, "rb");
    char json[8192], code[64], message[1024], hint[4096];
    char want[8192], got[8192];
    const char *start, *position;
    unsigned line, col;
    int n;
    if (!fgets(json, sizeof(json), in))
        fail("missing diagnostic", expected);
    finish(in);
    start = strstr(json, "\"code\":");
    position = strstr(json, "\"line\":");
    if (!start || !position ||
        sscanf(start, "\"code\":\"%63[^\"]", code) != 1 ||
        sscanf(position, "\"line\":%u,\"col\":%u,\"message\":\"%1023[^\"]\","
               "\"hint\":\"%4095[^\"]\"", &line, &col, message, hint) != 4)
        fail("invalid diagnostic", expected);
    n = snprintf(want, sizeof(want), "langc: %s: %u:%u: %s; %s\n",
                 code, line, col, message, hint);
    in = open_file(ERR, "rb");
    if (n < 0 || (size_t)n >= sizeof(want) ||
        fread(got, 1, sizeof(got), in) != (size_t)n ||
        memcmp(want, got, (size_t)n))
        fail("wrong standard error", expected);
    finish(in);
}

static void check(const char *path, int status, const char *expected)
{
    int actual = run(-1, OUT, "check", "--json", path);
    if (actual != status || !same(OUT, expected)) {
        fprintf(stderr, "gate: %s: expected exit %d and %s, got exit %d\n",
                fixture, status, expected, actual);
        if (++failures <= 4) {
            FILE *out = open_file(OUT, "rb");
            char line[1024];
            if (fgets(line, sizeof(line), out))
                fputs(line, stderr);
            finish(out);
        }
    } else if (status) {
        compare_diagnostic(expected);
    } else {
        compare(ERR, "build/empty.kiln");
    }
}

static void refusal(const char *path, int status, const char *expected)
{
    unsigned previous = failures;
    check(path, status, expected);
    if (previous != failures)
        return;
    run(status, OUT, "fmt", NULL, path);
    compare(OUT, "build/empty.kiln");
    compare_diagnostic(expected);
    run(status, OUT, "fmt", "--check", path);
    compare(OUT, "build/empty.kiln");
    compare_diagnostic(expected);
    ++invalid;
}

/* Check the fixed point even for fixtures outside test/s1. */
static void round_trip(const char *path, const char *canonical)
{
    int differs;
    run(0, FIRST, "fmt", NULL, path);
    compare(ERR, "build/empty.kiln");
    if (canonical)
        compare(FIRST, canonical);
    run(0, SECOND, "fmt", NULL, FIRST);
    compare(ERR, "build/empty.kiln");
    compare(FIRST, SECOND);
    run(0, OUT, "fmt", "--check", SECOND);
    compare(OUT, "build/empty.kiln");
    compare(ERR, "build/empty.kiln");
    differs = !same(path, FIRST);
    run(differs, OUT, "fmt", "--check", path);
    compare(OUT, "build/empty.kiln");
    compare(ERR, differs ? "test/s1/fmt-diff.err" : "build/empty.kiln");
    differences += differs;
}

/* Get the exit from the fixed expectation, independent of the compiler.
   The check still compares the whole JSON line, including the location. */
static int expectation(const char *path, Results *slice)
{
    FILE *in = open_file(path, "rb");
    char line[1024], ok[6];
    unsigned parsed, typed, count, tests;
    int success;
    if (!fgets(line, sizeof(line), in) ||
        sscanf(line, "{\"schema\":\"kiln-check-v1\",\"ok\":%5[a-z],"
               "\"counts\":{\"parsed\":%u,\"typed\":%u,\"laws_discharged\":%u,"
               "\"tests_passed\":%u", ok, &parsed, &typed, &count, &tests) != 5)
        fail("invalid expected counts", path);
    finish(in);
    success = !strcmp(ok, "true");
    if ((!success && strcmp(ok, "false")) || typed > parsed || count > typed ||
        tests > typed - count || success != (parsed == typed))
        fail("invalid expected status", path);
    if (slice) {
        if (success) {
            ++slice->passed;
            slice->laws += count;
            slice->tests += tests;
        } else {
            ++slice->refused;
            slice->prefix_laws += count;
            slice->prefix_tests += tests;
        }
    }
    return !success;
}

static void visit(const char *path)
{
    const char *ext = strrchr(path, '.');
    char expected[4096], canonical[4096];
    Results *slice = !strncmp(path, "test/s2/", 8) ? &s2 :
                     !strncmp(path, "test/s3/", 8) ? &s3 :
                     !strncmp(path, "test/s4/", 8) ? &s4 :
                     !strncmp(path, "test/s5/", 8) ? &s5 :
                     !strncmp(path, "test/s6/", 8) ? &s6 :
                     !strncmp(path, "test/s7/", 8) ? &s7 :
                     !strncmp(path, "test/s9/", 8) ? &s9 : NULL;
    int n;
    if (!ext || (strcmp(ext, ".kiln") && strcmp(ext, ".bad")))
        return;
    fixture = path;
    n = (int)(ext - path);
    if (n + sizeof(".expected") > sizeof(expected))
        fail("fixture name too long", path);
    sprintf(expected, "%.*s.expected", n, path);
    sprintf(canonical, "%.*s.fmt", n, path);
    if (!strcmp(ext, ".bad")) {
        if (slice)
            ++slice->syntax;
        refusal(path, 1, expected);
    } else if (slice || !strncmp(path, "test/s1/", 8)) {
        unsigned previous = failures;
        int status = expectation(expected, slice);
        const char *printed = canonical;
        if (slice && access(canonical, F_OK) && errno == ENOENT)
            printed = path;
        check(path, status, expected);
        if (previous != failures)
            return;
        round_trip(path, printed);
        if (!status) {
            /* A canonical relative import must keep its original directory. */
            int relative = slice == &s4 || slice == &s5 || slice == &s6 ||
                           slice == &s7 || slice == &s9;
            if (relative)
                compare(printed, SECOND);
            check(relative ? printed : SECOND, 0, expected);
        }
        if (slice != &s9)
            ++valid;
    } else {
        round_trip(path, NULL);
        ++valid;
    }
}

static void walk(const char *dir)
{
    DIR *stream = opendir(dir);
    struct dirent *entry;
    struct stat st;
    char path[4096];
    if (!stream)
        fail("cannot open directory", dir);
    for (;;) {
        int n;
        errno = 0;
        entry = readdir(stream);
        if (!entry)
            break;
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, ".."))
            continue;
        n = snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        if (n < 0 || (size_t)n >= sizeof(path))
            fail("path too long", dir);
        if (lstat(path, &st))
            fail("cannot read file status", path);
        if (S_ISDIR(st.st_mode))
            walk(path);
        else if (S_ISREG(st.st_mode))
            visit(path);
        fixture = dir;
    }
    if (errno || closedir(stream))
        fail("directory error", dir);
}

/* Materialise boundary inputs in build instead of checking in large files. */
static void limits(void)
{
    FILE *f;
    int i;
    fixture = "byte limit";
    f = open_file(SCRATCH, "wb");
    for (i = 0; i < 1048576; ++i)
        fputc(' ', f);
    finish(f);
    check(SCRATCH, 0, "test/s0/empty.expected");
    f = open_file(SCRATCH, "ab");
    fputc(' ', f);
    finish(f);
    refusal(SCRATCH, 1, "test/s1/oversize.expected");

    fixture = "canonical byte limit";
    f = open_file(SCRATCH, "wb");
    fputs("--", f);
    for (i = 2; i < 1048576; ++i)
        fputc('a', f);
    finish(f);
    refusal(SCRATCH, 1, "test/s1/wide.expected");

    fixture = "arena limit";
    f = open_file(SCRATCH, "wb");
    for (i = 0; i < 65536; ++i)
        fputs("--\n", f);
    finish(f);
    check(SCRATCH, 0, "test/s0/empty.expected");
    f = open_file(SCRATCH, "ab");
    fputs("--\n", f);
    finish(f);
    refusal(SCRATCH, 1, "test/s1/arena.expected");
}

static void boundary_files(void)
{
    FILE *f;
    int i;

    fixture = "CRLF, tab, CR and no final LF";
    f = open_file(SCRATCH, "wb");
    fputs("-- start  \r\n\ttest x:=\"a -- b\"\r-- stop\t", f);
    finish(f);
    check(SCRATCH, 1, "test/s1/crlf.expected");
    round_trip(SCRATCH, "test/s1/crlf.fmt");

    fixture = "invalid source byte";
    for (i = 0; i <= 255; i += 255) {
        f = open_file(SCRATCH, "wb");
        fputs("test x :=\r\n\t", f);
        fputc(i, f);
        finish(f);
        refusal(SCRATCH, 1, "test/s1/byte.expected");
    }

    fixture = "long application";
    f = open_file(SCRATCH, "wb");
    fputs("test flat := f", f);
    for (i = 0; i < 32766; ++i)
        fputs(" a", f);
    fputc('\n', f);
    finish(f);
    check(SCRATCH, 1, "test/s1/flat.expected");
    round_trip(SCRATCH, SCRATCH);

    fixture = "many items";
    f = open_file(SCRATCH, "wb");
    for (i = 0; i < 32768; ++i)
        fputs("test x := a\n", f);
    finish(f);
    check(SCRATCH, 1, "test/s1/many.expected");
    round_trip(SCRATCH, SCRATCH);
}

/* One evaluation of step opens 4095 closures. With the definitions
   and their types, 127 evaluations fit the file arena. The next one
   reaches its limit. Each evaluation has a new item budget. */
static void kernel_limits(void)
{
    FILE *seed, *out;
    int c;
    unsigned i;
    fixture = "kernel arena and item reset";
    seed = open_file("test/s2/arena.kiln", "rb");
    out = open_file(SCRATCH, "wb");
    while ((c = fgetc(seed)) != EOF)
        fputc(c, out);
    finish(seed);
    for (i = 1; i <= 126; ++i)
        fprintf(out, "def repeat%u : I := step %u\n", i, i % 2);
    finish(out);
    check(SCRATCH, 0, "test/s2/arena-full.expected");
    round_trip(SCRATCH, SCRATCH);
    out = open_file(SCRATCH, "ab");
    fputs("def repeat127 : I := step 1\n", out);
    finish(out);
    check(SCRATCH, 1, "test/s2/arena-over.expected");
    check(SCRATCH, 1, "test/s2/arena-over.expected");
    round_trip(SCRATCH, SCRATCH);
}

/* On the 64-bit TinyCC hosts a fresh Word256 description uses 4904
   bytes including its labels, count nodes and allocation headers. */
static void finite_limits(void)
{
    FILE *f;
    unsigned i;
    fixture = "finite presentation space";
    f = open_file(SCRATCH, "wb");
    for (i = 1; i <= 1710; ++i)
        fprintf(f, "def word%u : Type := Word256\n", i);
    finish(f);
    check(SCRATCH, 0, "test/s3/arena-full.expected");
    round_trip(SCRATCH, SCRATCH);
    f = open_file(SCRATCH, "ab");
    fputs("def word1711 : Type := Word256\n", f);
    finish(f);
    check(SCRATCH, 1, "test/s3/arena-over.expected");
    check(SCRATCH, 1, "test/s3/arena-over.expected");
    round_trip(SCRATCH, SCRATCH);

    fixture = "finite numeral budget";
    f = open_file(SCRATCH, "wb");
    fputs("def A : Type := Fin 1\nlaw first : Path A 0 0 := refl\n"
          "def oversize : Type := Fin ", f);
    for (i = 0; i < 65536; ++i)
        fputc('0', f);
    fputs("1\n", f);
    finish(f);
    check(SCRATCH, 1, "test/s3/numeral-fuel.expected");
    round_trip(SCRATCH, "test/s3/numeral-fuel.fmt");
}

static void import_limits(void)
{
    unsigned i;
    FILE *f = open_file(SCRATCH, "wb");
    fixture = "import work limit";
    for (i = 0; i < 256; ++i)
        fputs("import \"../test/s4/lib/Source.kiln\" (value)\n", f);
    finish(f);
    check(SCRATCH, 0, "test/s4/import-fit.expected");
    round_trip(SCRATCH, SCRATCH);
    f = open_file(SCRATCH, "ab");
    fputs("import \"../test/s4/lib/Source.kiln\" (value)\n", f);
    finish(f);
    check(SCRATCH, 1, "test/s4/import-limit.expected");
    round_trip(SCRATCH, SCRATCH);
}

static void plan(const char *file, const char *target, int status, const char *want)
{
    fixture = file;
    run(status, OUT, "plan", file, target);
    compare(OUT, want);
    if (status)
        compare_diagnostic(want);
    else
        compare(ERR, "build/empty.kiln");
}

int main(void)
{
    fixture = "version";
    run(0, OUT, "--version", NULL, NULL);
    compare(OUT, "test/s0/version.expected");
    fixture = "empty file";
    finish(open_file("build/empty.kiln", "wb"));
    check("build/empty.kiln", 0, "test/s0/empty.expected");
    fixture = "test/s0/one.kiln";
    check(fixture, 0, "test/s0/one.expected");
    fixture = "test/s0";
    check(fixture, 2, "test/s0/io.expected");
    if (!failures)
        puts("s0 gate: ok");
    fflush(stdout);

    fixture = "test/s1";
    refusal(fixture, 2, "test/s1/io.expected");
    walk("test");
    if (!differences)
        fail("no FMT_DIFF test", "test/s1");
    limits();
    boundary_files();
    kernel_limits();
    finite_limits();
    import_limits();
    if (failures) {
        fprintf(stderr, "gate: %u failed check comparisons\n", failures);
        return 1;
    }
    fixture = "usage";
    run(2, OUT, "fmt", "--check", NULL);
    compare(OUT, "build/empty.kiln");
    compare(ERR, "test/s1/usage.err");
    plan("test/s5/diamond.kiln", "all", 0, "test/s5/diamond.plan");
    plan("test/s5/alias.kiln", "both", 0, "test/s5/alias.plan");
    plan("test/s5/empty.kiln", "noneNeeded", 0, "test/s5/empty.plan");
    plan("test/s5/alias.kiln", "other", 1, "test/s5/noTarget.plan");
    plan("test/s5/cycle.kiln", "all", 1, "test/s5/cycle.expected");
    plan("test/s5/lateFault.kiln", "demo", 1, "test/s5/lateFault.expected");
    if (!s2.passed || !s2.refused || !s2.laws || !s2.prefix_laws)
        fail("missing kernel cases", "test/s2");
    if (!s3.passed || !s3.refused || !s3.laws || !s3.prefix_laws || !s3.syntax)
        fail("missing finite cases", "test/s3");
    printf("s1 gate: ok (%u .kiln fixed points, %u refusals, %u format differences)\n",
           valid, invalid, differences);
    puts("s2 limits: ok (130 items fit, item 131 refused twice)");
    printf("s2 gate: ok (%u successes, %u refusals, %u laws, %u prefix laws)\n",
           s2.passed, s2.refused, s2.laws, s2.prefix_laws);
    puts("s3 limits: ok (1710 words fit, word 1711 refused twice, numeral fuel)");
    printf("s3 gate: ok (%u successes, %u refusals, %u laws, %u prefix laws, "
           "%u syntax refusals)\n",
           s3.passed, s3.refused, s3.laws, s3.prefix_laws, s3.syntax);
    if (!s4.passed || !s4.refused || !s4.laws || !s4.tests ||
        !s4.prefix_laws || !s4.prefix_tests)
        fail("missing obligation cases", "test/s4");
    printf("s4 checks: ok (%u successes, %u refusals, %u laws, %u prefix laws, "
           "%u tests, %u prefix tests, %u syntax refusals)\n",
           s4.passed, s4.refused, s4.laws, s4.prefix_laws,
           s4.tests, s4.prefix_tests, s4.syntax);
    if (!s5.passed || !s5.refused || !s5.laws || !s5.tests ||
        !s5.prefix_laws || !s5.prefix_tests || !s5.syntax)
        fail("missing build cases", "test/s5");
    printf("s5 checks: ok (%u successes, %u refusals, %u laws, %u prefix laws, "
           "%u tests, %u prefix tests, %u syntax refusals)\n",
           s5.passed, s5.refused, s5.laws, s5.prefix_laws,
           s5.tests, s5.prefix_tests, s5.syntax);
    if (!s6.passed || !s6.refused || !s6.laws || !s6.tests ||
        !s6.prefix_laws || !s6.prefix_tests)
        fail("missing effect cases", "test/s6");
    printf("s6 checks: ok (%u successes, %u refusals, %u laws, %u prefix laws, "
           "%u tests, %u prefix tests, %u syntax refusals)\n",
           s6.passed, s6.refused, s6.laws, s6.prefix_laws,
           s6.tests, s6.prefix_tests, s6.syntax);
    if (s7.passed < 3 || s7.refused < 2 || s7.laws < 5 || s7.tests < 2 ||
        !s7.prefix_laws || !s7.prefix_tests)
        fail("missing worker cases", "test/s7");
    printf("s7 checks: ok (%u successes, %u refusals, %u laws, %u prefix laws, "
           "%u tests, %u prefix tests, %u syntax refusals)\n",
           s7.passed, s7.refused, s7.laws, s7.prefix_laws,
           s7.tests, s7.prefix_tests, s7.syntax);
    if (s9.passed != 3 || s9.refused != 7 || s9.laws != 3 ||
        s9.tests != 1 || s9.prefix_laws != 2 || s9.prefix_tests != 2 || s9.syntax)
        fail("missing circuit cases", "test/s9");
    printf("s9 checks: ok (%u successes, %u refusals, %u laws, %u prefix laws, "
           "%u tests, %u prefix tests, %u syntax refusals)\n",
           s9.passed, s9.refused, s9.laws, s9.prefix_laws,
           s9.tests, s9.prefix_tests, s9.syntax);
    printf("s9 format: ok (%u new fixed points, %u total)\n",
           s9.passed+s9.refused, valid+s9.passed+s9.refused);
    return 0;
}
