/* Check generated Kiln laws against small independent finite models.
   Use the installed reporting code in process, including its exit code. */
/* main.c sets the feature macros, so it comes before each system header. */
#define main kiln_main
#include "../src/main.c"
#undef main
#include <stdarg.h>
#include <unistd.h>

enum Outcome { TABLE_OK, TABLE_BAD, LAWS_OK, DIFFERENT };

static const char *const files[] = {
    "test/s0/one.expected", "test/s3/associativity.expected",
    "test/s3/matrix-ok.expected", "test/s3/matrix-different.expected"
};
static const char *const errors[] = {
    "",
    "langc: MONOID_ASSOC: 1:19: product is not associative; "
    "check both products of each triple\n",
    "",
    "langc: PATH_BOUNDARY: 7:24: wrong path value at 1; check the second endpoint\n"
};
static FILE *log_file, *totals;
static char want[4][1024], input[8192], *pretty, *again;
static Slot *arena;
static size_t length;
static unsigned accepted, refused, yes, no;

static void stop(const char *why)
{
    fprintf(log_file, "finite test failed: %s\n%s", why, input);
    exit(1);
}

static void add(const char *format, ...)
{
    int n;
    va_list args;
    va_start(args, format);
    n = vsnprintf(input + length, sizeof(input) - length, format, args);
    va_end(args);
    if (n < 0 || (size_t)n >= sizeof(input) - length)
        stop("input size");
    length += (size_t)n;
}

static int matches(FILE *stream, const char *text)
{
    char got[1024];
    size_t n = strlen(text);
    if (n > sizeof(got) || fflush(stream) || ftell(stream) != (long)n)
        return 0;
    rewind(stream);
    return fread(got, 1, n, stream) == n && !memcmp(text, got, n);
}

static void prepare(File *file, const char *src, char *out)
{
    size_t n;
    memset(arena, 0, file->used * sizeof(*arena));
    *file = (File){0};
    file->source = (Text){src, strlen(src)};
    file->arena = arena;
    if (!parse(file) || !print_file(file, out, &n))
        stop("parse or print");
    out[n] = 0;
}

static void sample(enum Outcome result)
{
    static File file;
    int status = result == TABLE_BAD || result == DIFFERENT;
    prepare(&file, input, pretty);
    prepare(&file, pretty, again);
    if (strcmp(pretty, again))
        stop("format fixed point");
    check_file(&file);
    rewind(stdout);
    rewind(stderr);
    if (report(&file, CHECK) != status || !matches(stdout, want[result]) ||
        !matches(stderr, errors[result]))
        stop(file.error.code ? file.error.code : "unexpected acceptance or counts");
    accepted += !status;
    refused += status;
    length = 0;
}

static void group(const char *name)
{
    char expected[80], actual[80];
    snprintf(actual, sizeof(actual), "%s %u %u\n", name, accepted, refused);
    if (!fgets(expected, sizeof(expected), totals) || strcmp(expected, actual))
        stop(actual);
    if (strcmp(name, "total")) {
        yes += accepted;
        no += refused;
    }
    accepted = refused = 0;
}

static const char *boolean(unsigned bit)
{
    return bit ? "true" : "false";
}

/* Fix a candidate unit. Enumerate each remaining table cell, including
   the cases where the unit is not the first element. */
static void table(unsigned n, unsigned unit, unsigned t[3][3])
{
    unsigned i, j;
    add("def x : Monoid := monoid %u %u 2 {", n, unit);
    for (i = 0; i < n; ++i)
        for (j = 0; j < n; ++j)
            add("%s%u", i || j ? ", " : "", t[i][j]);
    add("}\n");
}

static int associative(unsigned n, unsigned t[3][3])
{
    unsigned a, b, c;
    for (a = 0; a < n; ++a)
        for (b = 0; b < n; ++b)
            for (c = 0; c < n; ++c)
                if (t[a][t[b][c]] != t[t[a][b]][c])
                    return 0;
    return 1;
}

static void fill(unsigned n, unsigned unit, unsigned code, unsigned t[3][3])
{
    unsigned i, j;
    for (i = 0; i < n; ++i) {
        for (j = 0; j < n; ++j) {
            if (i == unit || j == unit) {
                t[i][j] = i == unit ? j : i;
            } else {
                t[i][j] = code % n;
                code /= n;
            }
        }
    }
}

static void monoids(void)
{
    unsigned n, unit, code, t[3][3];
    for (n = 1; n <= 3; ++n) {
        unsigned count = n == 3 ? 81 : n;
        for (unit = 0; unit < n; ++unit)
            for (code = 0; code < count; ++code) {
                fill(n, unit, code, t);
                table(n, unit, t);
                sample(associative(n, t) ? TABLE_OK : TABLE_BAD);
            }
    }
    group("monoids");
}

/* With three elements every reachable state has a word of length
   at most two. Count the distinct products of those words. */
static unsigned small_closure(unsigned t[3][3], unsigned l, unsigned r)
{
    unsigned seen[3] = {1, 0, 0};
    seen[l] = 1;
    seen[r] = 1;
    seen[t[l][l]] = 1;
    seen[t[l][r]] = 1;
    seen[t[r][l]] = 1;
    seen[t[r][r]] = 1;
    return seen[0] + seen[1] + seen[2];
}

static void contexts(void)
{
    unsigned code, p, q, v, t[3][3];
    for (code = 0; code < 81; ++code) {
        fill(3, 0, code, t);
        if (!associative(3, t))
            continue;
        for (p = 0; p < 9; ++p)
        for (q = 0; q < 9; ++q)
        for (v = 0; v < 3; ++v) {
            unsigned l = p / 3, r = p % 3, u = q / 3, w = q % 3;
            unsigned after = t[u][t[t[l][t[v][r]]][w]];
            table(3, 0, t);
            add("def A : Type := carrier x\n"
                "def C : Type := carrier (Tw x)\n"
                "def H : Type := quot (cell {v : Bool := gen {%u, %u}}) by x\n",
                l, r);
            add("law actions : Path (Prod C (Prod A (Prod A A))) "
                "(pair (times (Tw x) (pair %u %u) (pair %u %u)) "
                "(pair (act x (pair %u 0) %u) (pair (act x (pair 0 %u) %u) "
                "(act x (times (Tw x) (pair %u %u) (pair %u %u)) %u)))) "
                "(pair (pair %u %u) (pair %u (pair %u %u))) := refl\n",
                u, w, l, r, l, v, r, v, u, w, l, r, v,
                t[u][l], t[r][w], t[l][v], t[v][r], after);
            add("law image : Path A (fold (push v true (push v false (nilCell H)))) "
                "%u := refl\n", t[l][r]);
            add("law count : Path Type (digits (classes H)) (Fin %u) := refl\n",
                small_closure(t, l, r));
            sample(LAWS_OK);
        }
    }
    group("contexts");
}

/* Try every binary query word. One branch uses a freely chosen answer
   and successor. The second rotates the state and returns false. */
static unsigned answers(unsigned state, unsigned depth, unsigned machine[3])
{
    unsigned bits = 0, n, path;
    for (n = 1; n <= depth; ++n) {
        for (path = 0; path < (1u << n); ++path) {
            unsigned i, s = state, bit = 0;
            for (i = 0; i < n; ++i) {
                if ((path >> i) & 1u) {
                    bit = 0;
                    s = (s + 1) % 3;
                } else {
                    bit = machine[s] / 3;
                    s = machine[s] % 3;
                }
            }
            bits = 2 * bits + bit;
        }
    }
    return bits;
}

static void query(char name, unsigned depth)
{
    unsigned j;
    add("(observe %c {", name);
    for (j = 1; j < depth; ++j)
        add("hop true, ");
    add("hop false})");
}

static void behaviours(void)
{
    unsigned code, d;
    for (code = 0; code < 216; ++code)
    for (d = 1; d <= 3; ++d) {
        unsigned i, machine[3] = {code % 6, (code / 6) % 6, code / 36};
        unsigned a = answers(0, d, machine);
        unsigned b = answers(1, d, machine);
        unsigned c = answers(2, d, machine);
        unsigned count = 1 + (a != b) + (c != a && c != b);
        add("def M : Monoid := monoid 3 0 %u {0, 1, 2, 1, 1, 1, 2, 2, 2}\n", d);
        add("def Q : Type := quot (cocell {hop : Bool -> Bool := see {");
        for (i = 0; i < 3; ++i)
            add("%s%u -> %u, 0 -> %u", i ? ", " : "", machine[i] / 3,
                machine[i] % 3, (i + 1) % 3);
        add("}}) by M\n"
            "def a : Q := unfold Q 0\n"
            "def b : Q := unfold Q 1\n"
            "law count : Path Type (digits (classes Q)) (Fin %u) := refl\n", count);
        add("law query : Path (Prod Bool Bool) (pair ");
        query('a', d);
        add(" ");
        query('b', d);
        add(") (pair %s %s) := refl\n", boolean(machine[d - 1] / 3),
            boolean(machine[d % 3] / 3));
        add("law eq : Path Q a b := refl\n");
        sample(a == b ? LAWS_OK : DIFFERENT);
    }
    group("behaviours");
}

static unsigned set_word(char name, unsigned code)
{
    unsigned i, bits = 0;
    add("def %c : Q := ", name);
    for (i = 0; i < 3; ++i) {
        bits |= 1u << (code % 3);
        add("push add %u (", code % 3);
        code /= 3;
    }
    add("nilCell Q)))\n");
    return bits;
}

static void membership(char name, unsigned bits)
{
    add("law view%c : Path (Prod Bool (Prod Bool Bool)) "
        "(pair (member %c 0) (pair (member %c 1) (member %c 2))) "
        "(pair %s (pair %s %s)) := refl\n", name, name, name, name,
        boolean(bits & 1), boolean(bits & 2), boolean(bits & 4));
}

static void sets(void)
{
    unsigned i, j;
    for (i = 0; i < 27; ++i)
    for (j = 0; j < 27; ++j) {
        unsigned a, b;
        add("def Key : Type := Fin 3\ndef Q : Type := RuleSet 3\n");
        a = set_word('a', i);
        b = set_word('b', j);
        membership('a', a);
        membership('b', b);
        add("law eq : Path Q a b := refl\n");
        sample(a == b ? LAWS_OK : DIFFERENT);
    }
    group("sets");
}

static const char *const set2[] = {
    "nilCell R", "push add 0 (nilCell R)", "push add 1 (nilCell R)",
    "push add 0 (push add 1 (nilCell R))"
};

/* Compare positions directly. Only a finish strictly before the
   matching reader's start can contribute. */
static unsigned schedule(char name, const char *word, unsigned inputs)
{
    unsigned i, j, seen = 0;
    add("def %c : Q := ", name);
    for (i = 4; i > 0; --i) {
        char event = word[i - 1];
        add("push %s %u (", event >= 'a' ? "start" : "finish",
            (unsigned)(event == 'b' || event == 'B'));
    }
    add("nilCell Q))))\n");
    for (i = 0; i < 2; ++i)
        for (j = 0; j < 2; ++j)
            if (strchr(word, 'A' + j) < strchr(word, 'a' + i))
                seen |= 1u << (2 * i + j);
    return seen & inputs;
}

static void observations(char name, unsigned bits)
{
    add("law view%c : Path (Prod R R) (pair (before %c 0) (before %c 1)) "
        "(pair (%s) (%s)) := refl\n", name, name, name,
        set2[bits & 3], set2[bits >> 2]);
}

static void traces(void)
{
    static const char *const words[] = {
        "aAbB", "abAB", "abBA", "bBaA", "baBA", "baAB"
    };
    unsigned inputs, i, j;
    for (inputs = 0; inputs < 16; ++inputs)
    for (i = 0; i < 6; ++i)
    for (j = 0; j < 6; ++j) {
        unsigned a, b;
        add("def R : Type := RuleSet 2\n"
            "def Q : Type := Trace 2 (fun (k : Fin 2) => select k {%s, %s})\n",
            set2[inputs & 3], set2[inputs >> 2]);
        a = schedule('a', words[i], inputs);
        b = schedule('b', words[j], inputs);
        observations('a', a);
        observations('b', b);
        add("law eq : Path Q a b := refl\n");
        sample(a == b ? LAWS_OK : DIFFERENT);
    }
    group("traces");
}

static void counts(void)
{
    unsigned n, m;
    for (n = 0; n <= 6; ++n)
    for (m = 0; m <= 6; ++m) {
        unsigned i, lists = 1, words = 1, maps = 1;
        for (i = 0; i < n; ++i) {
            words *= m;
            lists += words;
            maps *= m + 1;
        }
        add("def A : Type := Fin %u\ndef B : Type := Fin %u\n"
            "def L : Type := List %u B\ndef D : Type := Map A B\n", n, m, n);
        add("law product : Path Type (digits (classes (Prod A B))) (Fin %u) := refl\n"
            "law lists : Path Type (digits (classes L)) (Fin %u) := refl\n"
            "law maps : Path Type (digits (classes D)) (Fin %u) := refl\n",
            n * m, lists, maps);
        sample(LAWS_OK);
    }
    group("counts");
}

int main(void)
{
    unsigned i;
    log_file = fdopen(dup(STDOUT_FILENO), "w");
    totals = fopen("test/matrix.expected", "r");
    arena = calloc(MAX_SLOTS, sizeof(Slot));
    pretty = malloc(MAX_BYTES + 1);
    again = malloc(MAX_BYTES + 1);
    if (!log_file || !totals || !arena || !pretty || !again)
        return 2;
    for (i = 0; i < 4; ++i) {
        FILE *in = fopen(files[i], "r");
        if (!in || !fgets(want[i], sizeof(want[i]), in) || fgetc(in) != EOF ||
            ferror(in) || fclose(in))
            stop(files[i]);
    }
    if (!freopen("build/matrix.out", "w+", stdout) ||
        !freopen("build/matrix.err", "w+", stderr))
        stop("output files");
    monoids();
    contexts();
    behaviours();
    sets();
    traces();
    counts();
    accepted = yes;
    refused = no;
    group("total");
    if (fgetc(totals) != EOF || ferror(totals) || fclose(totals))
        stop("trailing results");
    free(arena);
    free(pretty);
    free(again);
    fprintf(log_file, "s3 matrix: ok (%u comparisons, %u accepted, %u refused)\n",
            yes + no, yes, no);
    return fclose(log_file) != 0;
}
