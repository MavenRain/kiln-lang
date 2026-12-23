/* Link without either prover, the witness generator or the host. */
#include "../src/air_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EXPECT(c) do { if (!(c)) { \
    fprintf(stderr, "public verifier %d: %s\n", __LINE__, #c); exit(1); \
} } while (0)

static ZkDigest parse_digest(const char *text)
{
    unsigned i;
    ZkDigest d;
    EXPECT(strlen(text) == 64);
    for (i = 0; i < 32; ++i) {
        unsigned b;
        EXPECT(sscanf(text+2*i, "%2x", &b) == 1);
        d.bytes[i] = b;
    }
    return d;
}

static void answer(ZkDigest d, const char *want)
{
    ZkDigest k = parse_digest(want);
    EXPECT(!memcmp(&d, &k, 32));
}

static void transcript(void)
{
    static const unsigned first_six[] = {447, 523, 1783, 289, 262, 1741};
    ZkDigest claim, root[4], seal, leaf;
    ZkSalt salt;
    AirTranscript t;
    unsigned char row[22600] = {0}, header[32];
    AirShape shape;
    unsigned i;
    ZkE coin;
    EXPECT(air_size(241, &shape) == AIR_OK);
    air_header(header, &shape);
    for (i = 0; i < 128; ++i)
        root[i/32].bytes[i%32] = i;
    for (i = 0; i < 64; ++i)
        salt.bytes[i] = i;
    claim = parse_digest("d1b44601109215e20a319f8e13b8171206c888fa92461f988be63a1984b58f35");
    leaf = air_leaf(4096, 0, 0, &salt, row, sizeof(row));
    answer(leaf, "2e77bc767a6f082f795fb5dffd4739be6e8e30a10e1cc31af574711d5b3e593b");
    t = air_begin(&shape, header, claim, root[0]);
    answer(t.state, "ebcdfa54dec2ad9a83833a5ff784390b061ed629efae1f755cb4e08bb6777b54");
    EXPECT(air_coin(&t, AIR_POLE, 0, &coin));
    answer(t.state, "98d23bbe2485c9ba56a9ec0f42b94912a71714ee8352ce582f2893863a2120c1");
    EXPECT(coin.a.v == UINT64_C(0xbac98524be3bd298));
    EXPECT(coin.b.v == UINT64_C(0x1249b9420feca956));
    for (i = 1; i <= 10; ++i) {
        air_bind(&t, i, root[i%4]);
        if (i == 1) {
            EXPECT(air_coin(&t, AIR_ALPHA, 0, &coin));
            answer(t.state, "2d9d5b23a3cac23534c0c63e8921777b953f28f9653fbc193f2a8afdce508840");
        }
        if (i == 2) {
            EXPECT(air_coin(&t, AIR_LAMBDA, 0, &coin));
            answer(t.state, "90a4b9c574760540b3e2614d6fa2cdb990e98b15d17cb1096cb8c50eb8c50fcb");
        }
        if (i >= 2)
            EXPECT(air_coin(&t, AIR_ROUND_COIN, i-2, &coin));
    }
    answer(t.state, "48d780bfde349788b5253a338911334fa8a1f1bc3d33b0712841c14c6bec571a");
    seal = air_seal(&t, (ZkE){{7},{11}});
    answer(seal, "c8ae4524bf3cab4486aad9f24ab73cb574f9a59a7b5194aba52afb09cddd7c64");
    for (i = 0; i < 6; ++i)
        EXPECT(air_query(4096, seal, i) == first_six[i]);
}

static void bad_envelope(void)
{
    AirStatement s = {0};
    AirInitial first = {0};
    unsigned char *b = calloc(1, 6975857);
    AirShape shape;
    EXPECT(b);
    s.graph.workers = s.graph.worker_cap = 1;
    s.options.mode = AIR_BYTES;
    EXPECT(air_verify(&s, NULL, b, 6975856) == AIR_ARGUMENT);
    EXPECT(air_verify(&s, &first, b, 6975855) == AIR_LENGTH);
    EXPECT(air_verify(&s, &first, b, 6975857) == AIR_LENGTH);
    EXPECT(air_verify(&s, &first, b, 6975856) == AIR_HEADER);
    EXPECT(air_size(241, &shape) == AIR_OK);
    air_header(b, &shape);
    memset(b+352, 255, 8);
    EXPECT(air_verify(&s, &first, b, 6975856) == AIR_RESIDUE);
    memset(b+352, 0, 8);
    EXPECT(air_verify(&s, &first, b, 6975856) == AIR_PATH);
    s.options.step[0].decision = AIR_HIT;
    EXPECT(air_verify(&s, &first, b, 6975856) == AIR_OUTCOME);
    free(b);
}

int main(int argc, char **argv)
{
    if (argc == 2)
        return air_verify_input(argv[1]);
    EXPECT(argc == 1);
    transcript();
    bad_envelope();
    puts("s9 verifier: ok (separate link, transcript, openings and envelope checks)");
    return 0;
}
