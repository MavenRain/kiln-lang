/* Fixed answers from an independent byte encoder and tiny_sha3. */
#include "air_case.h"
#include "../src/sha3.h"

static AirWitness w;
static AirOptions options;
static AirStatement s, decoded;
static AirReceipt receipt;
static unsigned char message[AIR_PUBLIC_CAP + 1];

static void wire(unsigned used, unsigned m, unsigned length, unsigned proof,
                 const char *answer)
{
    unsigned char again[AIR_PUBLIC_CAP];
    AirShape shape;
    size_t i, n, more;
    EXPECT(air_shape(&s, &shape) == AIR_OK);
    EXPECT(shape.used == used && shape.m == m && shape.bytes == proof);
    EXPECT(air_encode(&s, message, length-1, &n) == AIR_LENGTH);
    EXPECT(air_encode(&s, message, sizeof(message), &n) == AIR_OK && n == length);
    expect_hash(zk_raw_hash(message, (ZkLength){n}), answer);
    for (i = 0; i < n; ++i)
        EXPECT(air_decode(message, i, &decoded) == AIR_LENGTH);
    EXPECT(air_decode(message, n+1, &decoded) == AIR_LENGTH);
    EXPECT(air_decode(message, n, &decoded) == AIR_OK);
    EXPECT(air_encode(&decoded, again, sizeof(again), &more) == AIR_OK);
    EXPECT(n == more && !memcmp(message, again, n));
    for (i = 0; i < 8; ++i) {
        message[i] ^= 1;
        EXPECT(air_decode(message, n, &decoded) == AIR_FORMAT);
        message[i] ^= 1;
    }
}

static void fixed(void)
{
    unsigned i;
    example(&w, &options, 0);
    EXPECT(air_commit(&w, &options, &s, &receipt) == AIR_OK);
    wire(241, 256, 236, 6975856,
         "d1b44601109215e20a319f8e13b8171206c888fa92461f988be63a1984b58f35");
    expect_hash(s.plan, "2d71cd71c2af9e8dd69db55c574c6b775cece6da763fda6617adbe5928cbee92");
    expect_hash(s.cache, "6ea1261df65355f23c9df216128165bf6c0a182aa836c305791820707c2042a7");
    example(&w, &options, 1);
    EXPECT(air_commit(&w, &options, &s, &receipt) == AIR_OK);
    wire(1127, 2048, 979, 7227856,
         "e4aad992273c4b85838cc0179e9d112cd077de92411f40bdf70ee1e3fe0dcec1");
    expect_hash(s.plan, "098ca127402b40e86320926c28c3888121a66d676e6c13a2b4f2e9298bbeb130");
    expect_hash(s.source, "1a57b21ecdc99e2ec7da3c1f09a794c10fe2d0228bc63da05db2ec725e916b7c");
    expect_hash(s.output, "072326e24de11eb0f03c602f1f69e615feb9b6c48ec20b7e8a88c7f107dcaf5d");
    expect_hash(receipt.command[0], "ad5c3bb57f9a360e3f39f479dcc46c82f2c6e7df7239eaf062e97a713a95a669");
    expect_hash(receipt.key[3], "b70a4623b209e6611d60958c7db9da3e7c5a54309c46bbebf769fd97c1d80b9b");
    for (i = 0; i < 4; ++i) {
        EXPECT(s.graph.rule[i].cmd.env[0].value[0] != 'C');
        w.cache[i] = (AirEntry){1, receipt.snapshot[i], receipt.binding[i]};
        options.step[i].decision = i == 1 ? AIR_RUN : AIR_HIT;
    }
    memcpy(w.file[1].bytes, "B#new", 5);
    EXPECT(air_commit(&w, &options, &s, &receipt) == AIR_OK);
    wire(1127, 2048, 979, 7227856,
         "a956839f3b03f71aee2c0526c65110f8f546af60f691afc0982bd18184396eff");
    expect_hash(receipt.key[1], "a4bb7423eb23d62e2fb59ef55416cd426fb524e670e3d181cccc125f729fe5a8");
    expect_hash(receipt.binding[3], "b806d2ed9723dea5caf22a6a9ed42f851f70b0f6ad924cab52596e418f1067b9");
    for (i = 0; i < 4; ++i) {
        w.cache[i] = (AirEntry){1, receipt.snapshot[i], receipt.binding[i]};
        options.step[i].decision = AIR_RUN;
        sha3_256(w.graph.rule[i].cmd.tool.digest.hex, "cc2", 3);
    }
    EXPECT(air_commit(&w, &options, &s, &receipt) == AIR_OK);
    wire(1127, 2048, 979, 7227856,
         "372457e0855aebea691d0d209bebccbbaf6948c12d280732c7d553401cb60662");
    expect_hash(receipt.key[3], "77339c692aa09cee676fe756797902cb36c5c9a5908b54cca915a92fc6855bf2");
}

static void admissions(void)
{
    AirShape a;
    unsigned i;
    static const size_t sizes[] = {6975856, 7055760, 7139760, 7227856};
    for (i = 0; i < 4; ++i) {
        EXPECT(air_size(256u << i, &a) == AIR_OK);
        EXPECT(a.bytes == sizes[i] && a.n == (4096u << i));
        EXPECT(a.h == 12+i && a.rounds == 9+i);
    }
    EXPECT(air_size(2049, &a) == AIR_LIMIT);
    EXPECT(air_size(0xffffffffu, &a) == AIR_LIMIT);
    example(&w, &options, 1);
    options.step[4].decision = AIR_RUN;
    EXPECT(air_commit(&w, &options, &s, &receipt) == AIR_OUTCOME);
    options.step[4].decision = AIR_SKIP;
    options.step[2].found = 1;
    EXPECT(air_commit(&w, &options, &s, &receipt) == AIR_OUTCOME);
    options.step[2].found = 0;
    options.step[0].decision = AIR_HIT;
    w.graph.rule[0].cmd.tool.deterministic = 0;
    EXPECT(air_commit(&w, &options, &s, &receipt) == AIR_OUTCOME);
    options.force = options.repeat = 1;
    for (i = 0; i < 4; ++i)
        options.step[i].decision = AIR_REPEAT;
    EXPECT(air_commit(&w, &options, &s, &receipt) == AIR_OK);
    options.step[0].decision = AIR_RUN;
    EXPECT(air_commit(&w, &options, &s, &receipt) == AIR_OUTCOME);
    options.step[0].decision = AIR_HIT;
    w.graph.rule[0].cmd.tool.deterministic = 1;
    EXPECT(air_commit(&w, &options, &s, &receipt) == AIR_OUTCOME);
    example(&w, &options, 1);
    w.file[0].n = 135;
    EXPECT(air_commit(&w, &options, &s, &receipt) == AIR_OK);
    w.file[0].n = 136;
    EXPECT(air_commit(&w, &options, &s, &receipt) == AIR_FILE);
    options.mode = AIR_DIGEST;
    w.file[0].n = 33;
    EXPECT(air_commit(&w, &options, &s, &receipt) == AIR_FILE);
    for (i = 0; i < 6; ++i)
        w.file[i].n = 32;
    EXPECT(air_commit(&w, &options, &s, &receipt) == AIR_OK);
    w.graph.count = 9;
    EXPECT(air_count(&w.graph, &a) == AIR_PLAN);
    w.graph.count = 4;
    w.graph.rule[0].cmd.argc = 17;
    EXPECT(air_count(&w.graph, &a) == AIR_PLAN);
    w.graph.rule[0].cmd.argc = 2;
    w.graph.rule[0].cmd.envc = 9;
    EXPECT(air_count(&w.graph, &a) == AIR_PLAN);
    w.graph.rule[0].cmd.envc = 1;
    w.graph.rule[0].count = 9;
    EXPECT(air_count(&w.graph, &a) == AIR_PLAN);
}

static void codec(void)
{
    size_t n;
    unsigned i;
    AirShape a;
    BuildGraph *g = &w.graph;
    example(&w, &options, 1);
    EXPECT(air_commit(&w, &options, &s, &receipt) == AIR_OK);
    EXPECT(air_encode(&s, message, sizeof(message), &n) == AIR_OK && n == 979);
    EXPECT(air_decode(message, 32768, &decoded) == AIR_LENGTH);
    EXPECT(air_decode(message, 32769, &decoded) == AIR_LENGTH);
    EXPECT(air_decode(message, (size_t)-1, &decoded) == AIR_LENGTH);
    for (i = 8; i < 16; ++i) {
        message[i] ^= 1;
        EXPECT(air_decode(message, n, &decoded) == AIR_FORMAT);
        message[i] ^= 1;
    }
    /* Offsets measured in the fixed public encoding. */
    EXPECT(!memcmp(message+64, "\x0f\0\0\0kiln-command-v1", 19));
    message[68] ^= 1;
    EXPECT(air_decode(message, n, &decoded) == AIR_FORMAT);
    message[68] ^= 1;
    EXPECT(!memcmp(message+136, "LANG\1\0\0\0\0", 9));
    message[144] = 'X';
    EXPECT(air_decode(message, n, &decoded) == AIR_FORMAT);
    message[144] = 0;
    for (i = 0; i < 3; ++i) {
        unsigned offset = n-204+4*i;
        unsigned old = message[offset];
        message[offset] = 2;
        EXPECT(air_decode(message, n, &decoded) == AIR_OUTCOME);
        message[offset] = old;
    }
    for (i = 0; i < 8; ++i) {
        unsigned offset = n-192+8*i;
        unsigned old = message[offset];
        message[offset] = i < 4 ? 0 : 1;
        EXPECT(air_decode(message, n, &decoded) == AIR_OUTCOME);
        message[offset] = old;
        message[offset+4] = 1;
        EXPECT(air_decode(message, n, &decoded) == AIR_OUTCOME);
        message[offset+4] = 0;
    }
    EXPECT(air_decode(message, n, &decoded) == AIR_OK);
    w.cache[0].valid = 2;
    EXPECT(air_commit(&w, &options, &s, &receipt) == AIR_WITNESS);
    w.cache[0].valid = 0;
    g->workers = g->worker_cap = 8;
    EXPECT(air_count(g, &a) == AIR_OK);
    g->worker_cap = 9;
    EXPECT(air_count(g, &a) == AIR_PLAN);
    g->workers = 9;
    g->worker_cap = 8;
    EXPECT(air_count(g, &a) == AIR_PLAN);
    g->workers = 0;
    EXPECT(air_count(g, &a) == AIR_PLAN);
    g->workers = 2;
    g->capacity = 9;
    EXPECT(air_count(g, &a) == AIR_PLAN);
    g->capacity = 4;
    g->rule[0].cmd.tool.digest.hex[0] = 'A';
    EXPECT(air_count(g, &a) == AIR_PLAN);
    g->rule[0].cmd.tool.digest.hex[0] = '0';
    memset(g->rule[0].cmd.env[0].value, ' ', 64);
    EXPECT(air_count(g, &a) == AIR_PLAN);
    g->rule[0].cmd.env[0].value[63] = 0;
    EXPECT(air_count(g, &a) == AIR_OK);
    g->rule[0].cmd.env[0].value[1] = 127;
    EXPECT(air_count(g, &a) == AIR_PLAN);
}

static void discovered(void)
{
    BuildCmd *cmd;
    AirShape shape;
    size_t n;
    example(&w, &options, 1);
    cmd = &w.graph.rule[1].cmd;
    cmd->args[1].kind = ARG_DISCOVER;
    cmd->args[3] = cmd->args[1];
    cmd->argc = 4;
    options.step[1].found = 2;
    EXPECT(air_commit(&w, &options, &s, &receipt) == AIR_OK);
    EXPECT(air_encode(&s, message, sizeof(message), &n) == AIR_OK);
    EXPECT(air_decode(message, n, &decoded) == AIR_OK);
    options.step[1].found = 4;
    EXPECT(air_commit(&w, &options, &s, &receipt) == AIR_OUTCOME);
    message[n-192+8+4] = 4;
    EXPECT(air_decode(message, n, &decoded) == AIR_OUTCOME);
    s.options.step[1].found = 6;
    EXPECT(air_shape(&s, &shape) == AIR_OUTCOME);
}

int main(void)
{
    fixed();
    admissions();
    codec();
    discovered();
    puts("s9 statements: ok (4 fixed byte encodings, all proper prefixes and suffix checks)");
    return 0;
}
