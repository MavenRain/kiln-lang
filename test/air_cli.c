/* Exercise private stdin, the independent public root and both public
   stdin verifiers. The child receives no environment or private path. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include "air_case.h"
#include "files.h"
#include <sys/wait.h>

static AirStatement s;
static AirWitness w;
static AirReceipt receipt;
static AirOptions options;
static unsigned char input[4096];
static int home;
static unsigned calls;

static void invoke(const char *name, char **argv, const char *in, int status,
                   const char *out, const char *error)
{
    pid_t pid;
    int result;
    char a[128], b[128];
    snprintf(a, sizeof(a), "%s.out", name);
    snprintf(b, sizeof(b), "%s.err", name);
    pid = fork();
    NEED(pid >= 0);
    if (!pid) {
        int x = openat(home, in, O_RDONLY);
        int y = openat(home, a, O_WRONLY | O_CREAT | O_EXCL, 0600);
        int z = openat(home, b, O_WRONLY | O_CREAT | O_EXCL, 0600);
        char *env[] = {NULL};
        NEED(x >= 0 && y >= 0 && z >= 0);
        NEED(dup2(x, 0) == 0 && dup2(y, 1) == 1 && dup2(z, 2) == 2);
        NEED(!close(x) && !close(y) && !close(z));
        execve(argv[0], argv, env);
        _exit(127);
    }
    NEED(waitpid(pid, &result, 0) == pid);
    if (!WIFEXITED(result) || WEXITSTATUS(result) != status)
        fprintf(stderr, "command %s, status %d, files %s/%s, %s\n", name, result, workspace, a, b);
    NEED(WIFEXITED(result) && WEXITSTATUS(result) == status);
    if (out)
        exact_file(home, a, out, strlen(out));
    if (error)
        exact_file(home, b, error, strlen(error));
    ++calls;
}

/* With independent OS proofs, changed inputs can draw the same
   first index. Separate a wrong first opening from a later failed
   equation. The expected diagnostic below is always AIR_PATH. */
static unsigned position(const unsigned char *stream, const char *root)
{
    Digest d;
    ZkDigest first, claim, child;
    ZkE coin;
    AirTranscript t;
    AirShape shape;
    unsigned n = zk_read(stream), i;
    const unsigned char *p = stream+4+n;
    strcpy(d.hex, root);
    NEED(air_from_hex(&d, &first));
    NEED(air_size(zk_read(p+8), &shape) == AIR_OK);
    claim = zk_raw_hash(stream+4, (ZkLength){n});
    t = air_begin(&shape, p, claim, first);
    NEED(air_coin(&t, AIR_POLE, 0, &coin));
    p += 32;
    for (i = 1; i <= shape.rounds+1; ++i) {
        memcpy(child.bytes, p, 32);
        p += 32;
        air_bind(&t, i, child);
        if (i == 1)
            NEED(air_coin(&t, AIR_ALPHA, 0, &coin));
        if (i == 2)
            NEED(air_coin(&t, AIR_LAMBDA, 0, &coin));
        if (i >= 2)
            NEED(air_coin(&t, AIR_ROUND_COIN, i-2, &coin));
    }
    NEED(zk_decode_e(p, &coin));
    return air_query(shape.n, air_seal(&t, coin), 0);
}

static void files_case(void)
{
    char *make[] = {"build/langc", "prove", "test/s9/Empty.kiln", "emptyPlan", NULL};
    char *later[] = {"build/langc", "prove", "test/s9/Late.kiln", "done", NULL};
    char *target[] = {"build/langc", "prove", "test/s5/empty.kiln", "noneNeeded", NULL};
    char *wrong[] = {"build/langc", "verify", "ABC", NULL};
    char root[66];
    char *host[] = {"build/langc", "verify", root, NULL};
    char *only[] = {"build/air-verify", root, NULL};
    unsigned char *buf;
    size_t n, public, length;
    unsigned i;
    int fd;
    const char *json =
        "{\"schema\":\"kiln-check-v1\",\"ok\":false,\"counts\":{\"parsed\":3,\"typed\":1,"
        "\"laws_discharged\":0,\"tests_passed\":0,\"circuit_rows\":256},"
        "\"diagnostics\":[{\"code\":\"PATH_BOUNDARY\",\"def\":\"bad\",\"line\":2,\"col\":25,"
        "\"message\":\"wrong path value at 1\",\"hint\":\"check the second endpoint\"}]}\n";
    const char *not_prove =
        "{\"schema\":\"kiln-check-v1\",\"ok\":false,\"counts\":{\"parsed\":3,\"typed\":3,"
        "\"laws_discharged\":1,\"tests_passed\":0,\"circuit_rows\":0},"
        "\"diagnostics\":[{\"code\":\"AIR_NAME\",\"def\":\"\",\"line\":0,\"col\":0,"
        "\"message\":\"unknown circuit\",\"hint\":\"give a checked prove item in the file\"}]}\n";
    example(&w, &options, 0);
    EXPECT(air_commit(&w, &options, &s, &receipt) == AIR_OK);
    EXPECT(air_encode(&s, input+4, sizeof(input)-4, &n) == AIR_OK && n == 236);
    expect_hash(zk_raw_hash(input+4, (ZkLength){n}),
                "d1b44601109215e20a319f8e13b8171206c888fa92461f988be63a1984b58f35");
    zk_word(input, n);
    public = 4+n;
    memcpy(input+public, w.blind, 128);
    length = public+128+8*65;
    put_bytes(home, "short", input, length-1);
    put_bytes(home, "extra", input, length+1);
    put_bytes(home, "private", input, length);
    invoke("later", later, "private", 1, json,
           "langc: PATH_BOUNDARY: 2:25: wrong path value at 1; check the second endpoint\n");
    invoke("ordinary", target, "private", 1, not_prove,
           "langc: AIR_NAME: 0:0: unknown circuit; give a checked prove item in the file\n");
    invoke("short", make, "short", 1, "", "langc: AIR_LENGTH\n");
    invoke("extra", make, "extra", 1, "", "langc: AIR_LENGTH\n");
    invoke("format", wrong, "private", 1, "", "langc: AIR_FORMAT\n");
    invoke("proof", make, "private", 0, NULL, NULL);
    fd = openat(home, "proof.err", O_RDONLY);
    NEED(fd >= 0 && read(fd, root, sizeof(root)) == 65 && root[64] == '\n' && !close(fd));
    root[64] = 0;
    NEED(strspn(root, "0123456789abcdef") == 64);
    length = public+6975856;
    buf = malloc(length+1);
    NEED(buf);
    memcpy(buf, input, public);
    fd = openat(home, "proof.out", O_RDONLY);
    NEED(fd >= 0 && read(fd, buf+public, 6975857) == 6975856 && !close(fd));
    NEED(!memcmp(buf+public, "KILNSTK1", 8));
    put_bytes(home, "public", buf, length);
    invoke("accept", only, "public", 0, "ok\n", "");
    invoke("host", host, "public", 0, "ok\n", "");
    invoke("truncated", host, "short", 1, "", "langc: AIR_LENGTH\n");
    buf[length] = 0;
    put_bytes(home, "tail", buf, length+1);
    invoke("tail", only, "tail", 1, "", "langc: AIR_LENGTH\n");
    for (i = 0; i < 4; ++i) {
        char label[32];
        unsigned pos = public-128+32*i;
        snprintf(label, sizeof(label), "changed%u", i);
        unsigned before = position(buf, root), j;
        for (j = 1; j <= 255; ++j) {
            buf[pos] ^= j;
            if (position(buf, root) != before)
                break;
            buf[pos] ^= j;
        }
        NEED(j <= 255);
        put_bytes(home, label, buf, length);
        invoke(label, only, label, 1, "", "langc: AIR_PATH\n");
        buf[pos] ^= j;
    }
    root[0] = root[0] == '0' ? '1' : '0';
    invoke("root", host, "public", 1, "", "langc: AIR_PATH\n");
    free(buf);
}

static void refusal(const char *name, char **args, const unsigned char *p, size_t n,
                    const char *reply)
{
    put_bytes(home, name, p, n);
    invoke(name, args, name, 1, "", reply);
}

static void diamond_case(void)
{
    char *make[] = {"build/langc","prove","test/s9/Diamond.kiln","steps",NULL};
    char root[66];
    char *host[] = {"build/langc","verify",root,NULL};
    char *only[] = {"build/air-verify",root,NULL};
    unsigned char *buf;
    unsigned i;
    size_t n, length, files;
    int fd;
    memset(input, 0, sizeof(input));
    example(&w, &options, 1);
    NEED(air_commit(&w, &options, &s, &receipt) == AIR_OK);
    NEED(air_encode(&s, input+4, sizeof(input)-4, &n) == AIR_OK && n == 979);
    expect_hash(zk_raw_hash(input+4, (ZkLength){n}),
                "e4aad992273c4b85838cc0179e9d112cd077de92411f40bdf70ee1e3fe0dcec1");
    zk_word(input, 32769);
    refusal("cap", make, input, 4, "langc: AIR_LENGTH\n");
    zk_word(input, n);
    memcpy(input+983, w.blind, 128);
    files = 983+128+8*65;
    refusal("ninth", make, input, files+65, "langc: AIR_LENGTH\n");
    input[983+128] = 2;
    refusal("valid", make, input, files, "langc: AIR_WITNESS\n");
    input[983+128] = 0;
    zk_word(input+files, 136);
    refusal("large", make, input, files+4, "langc: AIR_FILE\n");
    n = files;
    for (i = 0; i < 6; ++i) {
        const AirFile *f = w.file+i;
        zk_word(input+n, f->n);
        memcpy(input+n+4, f->bytes, f->n);
        n += 4+f->n;
    }
    refusal("fileEOF", make, input, n-1, "langc: AIR_LENGTH\n");
    memcpy(input+n, w.visits, 16);
    length = n+16;
    NEED(length == 1684);
    refusal("visitEOF", make, input, length-1, "langc: AIR_LENGTH\n");
    input[n] = '?';
    refusal("visit", make, input, length, "langc: AIR_WITNESS\n");
    memcpy(input+n, "+0+1-0-1+2-2+3-3", 16);
    refusal("early", make, input, length, "langc: AIR_CONSTRAINT\n");
    memcpy(input+n, w.visits, 16);
    input[4+32] ^= 1;
    refusal("tool", make, input, length, "langc: AIR_WITNESS\n");
    refusal("beforePrivate", make, input, 983, "langc: AIR_WITNESS\n");
    input[4+32] ^= 1;
    input[4+144] = 'C';
    refusal("hidden", make, input, length, "langc: AIR_FORMAT\n");
    input[4+144] = 0;
    input[983-192] = 0;
    refusal("outcome", make, input, length, "langc: AIR_OUTCOME\n");
    input[983-192] = 2;
    put_bytes(home, "witness", input, length);
    invoke("diamond", make, "witness", 0, NULL, NULL);
    fd = openat(home, "diamond.err", O_RDONLY);
    NEED(fd >= 0 && read(fd, root, sizeof(root)) == 65 && root[64] == '\n' && !close(fd));
    root[64] = 0;
    NEED(strspn(root, "0123456789abcdef") == 64);
    length = 983+7227856;
    buf = malloc(length+1);
    NEED(buf);
    memcpy(buf, input, 983);
    fd = openat(home, "diamond.out", O_RDONLY);
    NEED(fd >= 0 && read(fd, buf+983, 7227857) == 7227856 && !close(fd));
    NEED(!memcmp(buf+983, "KILNSTK1", 8));
    put_bytes(home, "plain", buf, length);
    invoke("full", only, "plain", 0, "ok\n", "");
    invoke("fullHost", host, "plain", 0, "ok\n", "");
    i = root[0];
    root[0] = 'F';
    invoke("upper", host, "plain", 1, "", "langc: AIR_FORMAT\n");
    root[0] = i;
    buf[983] ^= 1;
    refusal("header", only, buf, length, "langc: AIR_HEADER\n");
    buf[983] ^= 1;
    buf[983+464] ^= 1;
    refusal("salt", only, buf, length, "langc: AIR_PATH\n");
    buf[983+464] ^= 1;
    buf[length] = 0;
    refusal("proofCap", only, buf, length+1, "langc: AIR_LENGTH\n");
    memset(buf+983+464+64, 255, 8);
    refusal("residue", only, buf, length, "langc: AIR_RESIDUE\n");
    free(buf);
}

int main(int argc, char **argv)
{
    NEED(argc == 2);
    home = test_tree(argv[1]);
    printf("s9 streams %s\n", workspace);
    fflush(stdout);
    files_case();
    NEED(calls == 15);
    diamond_case();
    NEED(calls == 35 && !close(home));
    puts("s9 streams: ok (35 replies, 4 public accepts, 29 refusals, 2 private proofs)");
    return 0;
}
