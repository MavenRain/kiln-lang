/* Exercise internal counters at their last valid and first invalid
   values. Only this link substitutes a trial decoder. */
#include "air_case.h"
#include "../src/air_rows.c"

static unsigned reject_count, trials;
static int decode_trial(const unsigned char *bytes, ZkE *coin)
{
    ZkDigest frame;
    memcpy(&frame, bytes, 32);
    if (!trials)
        expect_hash(frame, "fce9beaaaeab09200bd65a737d532949ac1c3cbaa0f255f120938bf853d6fdfb");
    if (++trials <= reject_count) {
        if (trials & 1)
            return 0;
        *coin = (ZkE){{1},{0}};
        return 1;
    }
    return zk_decode_e(bytes, coin);
}

#define zk_decode_e decode_trial
#include "../src/air_protocol.c"
#undef zk_decode_e

static void challenges(void)
{
    AirTranscript initial = {0}, t;
    ZkE coin = {{9},{8}};
    initial.n = 4096;
    t = initial;
    reject_count = 16;
    trials = 0;
    EXPECT(!air_coin(&t, AIR_POLE, 0, &coin));
    EXPECT(trials == 16 && !memcmp(&t, &initial, sizeof(t)));
    EXPECT(coin.a.v == 9 && coin.b.v == 8);
    reject_count = 15;
    trials = 0;
    EXPECT(air_coin(&t, AIR_POLE, 0, &coin));
    EXPECT(trials == 16 && coin.a.v == UINT64_C(0x6e9da09805c47cda));
    EXPECT(coin.b.v == UINT64_C(0x5f2faee174c960bb));
    expect_hash(t.state, "da7cc40598a09d6ebb60c974e1ae2f5fd2313a00f2f0dfbace6e5cf96bd30757");
}

static void layout_capacity(void)
{
    AirCircuit *c = calloc(1, sizeof(*c));
    Layout p = {0};
    unsigned i;
    EXPECT(c);
    p.c = c;
    for (i = 0; i < 2048; ++i)
        EXPECT(append(&p, AIR_RANDOM) == i && !p.error);
    append(&p, AIR_EVENT);
    EXPECT(p.error == AIR_LIMIT && c->shape.used == 2048 && c->row[0].op == AIR_RANDOM);
    p.error = AIR_OK;
    for (i = 0; i < 4096; ++i)
        put(&p, fixed_byte(3));
    EXPECT(p.length == 4096 && !p.error);
    put(&p, fixed_byte(1));
    EXPECT(p.error == AIR_LIMIT && p.length == 4096 && p.msg[4095].value == 3);
    p.error = AIR_OK;
    c->shape.used = 0;
    p.length = 4079;
    EXPECT(hash_message(&p, NULL, BUILD_SLOTS, 0) == 750 && !p.error);
    EXPECT(c->row[725].port[135].value == 0x86);
    p.length = 4080;
    EXPECT(!hash_message(&p, NULL, BUILD_SLOTS, 0) && p.error == AIR_LIMIT);
    EXPECT(c->shape.used == 751);
    memset(c, 0, sizeof(*c));
    c->shape.used = 2;
    c->row[1].port[0] = read_byte(1, 0);
    EXPECT(weights(c) == AIR_PLAN);
    c->row[1].port[0] = read_byte(0, 0);
    c->row[1].port[1] = read_byte(0, 0);
    EXPECT(weights(c) == AIR_OK);
    EXPECT(c->row[0].port[0].weight == -2 && c->row[0].port[0].id == 1);
    free(c);
}

int main(void)
{
    challenges();
    layout_capacity();
    puts("s9 internal limits: ok (16 trials, 2048 rows, 4096 cells, 30 blocks, duplicate read)");
    return 0;
}
