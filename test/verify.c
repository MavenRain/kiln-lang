/* This program never links the prover. Compare the independent
   opening, including two proofs that authenticate false equations. */
#include "pvector.h"

static ZkProof proof;
static unsigned accepted, rejected, sizes, flips;
static const ZkCommitment root = {{
    0xb6,0x8e,0xda,0x01,0xf7,0xa4,0x27,0xf6,
    0xc1,0xe0,0x88,0x7a,0x53,0x52,0xf3,0x1e,
    0x35,0xc2,0x46,0x09,0xaf,0xfb,0x3e,0x73,
    0x02,0x22,0x3c,0xad,0x9b,0xa7,0x2e,0x9e
}};

static void check(const ZkClaim *c, const ZkCommitment *r, ZkView p, ZkStatus want)
{
    ZkStatus got = zk_verify(c, r, p);
    if (got != want)
        fprintf(stderr, "verify %u len %zu got %d expected %d\n",
                accepted + rejected, p.length.n, got, want);
    REQUIRE(got == want);
    if (got == ZK_OK)
        ++accepted;
    else
        ++rejected;
}

static void public_inputs(ZkClaim c)
{
    ZkView p = view(&proof);
    ZkCommitment wrong = root;
    ZkClaim other = c;
    unsigned i;
    check(NULL, &root, p, ZK_ARGUMENT);
    check(&c, NULL, p, ZK_ARGUMENT);
    check(&c, &root, (ZkView){NULL, {4276}}, ZK_ARGUMENT);
    other.rows.n = 0;
    check(&other, &root, p, ZK_SIZE);
    other.rows.n = 1025;
    check(&other, &root, p, ZK_SIZE);
    other.rows.n = 16;
    check(&other, &root, p, ZK_SHORT);
    other = c;
    other.value.v = UINT64_MAX;
    check(&other, &root, p, ZK_FIELD);
    other.value.v = c.value.v - 1;
    check(&other, &root, p, ZK_PUBLIC);
    other = c;
    for (i = 0; i < 32; ++i) {
        other.context.bytes[i] ^= 128;
        check(&other, &root, p, ZK_PUBLIC);
        other.context.bytes[i] ^= 128;
        wrong.bytes[i] ^= 128;
        check(&c, &wrong, p, ZK_COMMITMENT);
        wrong.bytes[i] ^= 128;
    }
    for (i = 0; i < 4276; ++i) {
        check(&c, &root, (ZkView){p.data, {i}}, ZK_SHORT);
        ++sizes;
    }
    check(&c, &root, (ZkView){p.data, {4277}}, ZK_TRAILING);
    check(&c, &root, (ZkView){p.data, {763861}}, ZK_TRAILING);
    check(&c, &root, (ZkView){p.data, {SIZE_MAX}}, ZK_TRAILING);
}

static void flip(ZkClaim c, unsigned off, ZkStatus want)
{
    proof.bytes[off] ^= 1;
    check(&c, &root, view(&proof), want);
    proof.bytes[off] ^= 1;
    ++flips;
}

static void illegal(ZkClaim c, unsigned off)
{
    static const unsigned char p[] = {1,0,0,0,255,255,255,255};
    unsigned char saved[8];
    memcpy(saved, proof.bytes + off, 8);
    memcpy(proof.bytes + off, p, 8);
    check(&c, &root, view(&proof), ZK_FIELD);
    memset(proof.bytes + off, 255, 8);
    check(&c, &root, view(&proof), ZK_FIELD);
    memcpy(proof.bytes + off, saved, 8);
}

static void swap(ZkClaim c, unsigned a, unsigned b, unsigned n, ZkStatus want)
{
    unsigned char tmp[1008], *s = proof.bytes;
    REQUIRE(n <= sizeof(tmp) && a + n <= b && b + n <= 4276);
    memcpy(tmp, s + a, n);
    memcpy(s + a, s + b, n);
    memcpy(s + b, tmp, n);
    check(&c, &root, view(&proof), want);
    memcpy(s + b, s + a, n);
    memcpy(s + a, tmp, n);
}

static void wire(ZkClaim c)
{
    static const unsigned excess[] = {1025, 2049, 16385, 12, 193};
    unsigned char *s = proof.bytes;
    unsigned i, j, t, off = 244;
    for (i = 0; i < 244; ++i)
        flip(c, i, i < 8 ? ZK_FORMAT : i < 28 ? ZK_SIZE :
             i < 68 ? ZK_PUBLIC : i < 100 ? ZK_COMMITMENT : ZK_TRANSCRIPT);
    illegal(c, 60);
    illegal(c, 196);
    illegal(c, 204);
    for (i = 0; i < 5; ++i) {
        unsigned char old[4];
        unsigned char *p = s + 8 + 4 * i;
        memcpy(old, p, 4);
        for (j = 0; j < 4; ++j)
            p[j] = (unsigned char)(excess[i] >> (8*j));
        check(&c, &root, view(&proof), ZK_SIZE);
        memset(p, 255, 4);
        check(&c, &root, view(&proof), ZK_SIZE);
        memcpy(p, old, 4);
    }
    for (t = 0; t < 4; ++t)
        for (j = 0; j < 4; ++j) {
            unsigned pair = j ? 32 : 48;
            unsigned count = 8 + pair + 64 + 32 * (6 - j);
            unsigned path = off + 8 + pair + 64;
            for (i = 0; i < count; ++i)
                flip(c, off + i, i < 8 ? ZK_ORDER : ZK_OPENING);
            for (i = 0; i < pair; i += 8)
                illegal(c, off + 8 + i);
            swap(c, off + 8, off + (j ? 24 : 16), j ? 16 : 8, ZK_OPENING);
            swap(c, path, path + 32, 32, ZK_OPENING);
            off += count;
        }
    REQUIRE(off == 4276 && flips == 4276);
    swap(c, 68, 100, 32, ZK_COMMITMENT);
    swap(c, 100, 132, 32, ZK_TRANSCRIPT);
    swap(c, 244, 244 + 1008, 1008, ZK_ORDER);
    /* An earlier error must win even with a bad field and opening. */
    s[0] ^= 1;
    s[100] ^= 1;
    s[244] ^= 1;
    memset(s + 252, 255, 8);
    check(&c, &root, (ZkView){s, {4275}}, ZK_SHORT);
    check(&c, &root, view(&proof), ZK_FORMAT);
    s[0] ^= 1;
    check(&c, &root, view(&proof), ZK_TRANSCRIPT);
    s[100] ^= 1;
    check(&c, &root, view(&proof), ZK_ORDER);
    s[244] ^= 1;
    check(&c, &root, view(&proof), ZK_FIELD);
}

int main(int argc, char **argv)
{
    ZkClaim c = instance(8);
    REQUIRE(argc == 2);
    Silent check_io = silent();
    small_wire(argv[1], "valid.hex", &proof);
    check(&c, &root, view(&proof), ZK_OK);
    public_inputs(c);
    wire(c);
    small_wire(argv[1], "fold.hex", &proof);
    check(&c, &root, view(&proof), ZK_FOLD);
    small_wire(argv[1], "final.hex", &proof);
    check(&c, &root, view(&proof), ZK_FINAL);
    small_wire(argv[1], "valid.hex", &proof);
    check(&c, &root, view(&proof), ZK_OK);
    unheard(check_io);
    REQUIRE(sizes == 4276 && accepted == 2 && rejected == 8829);
    printf("s8 standalone: %u accepted, %u refused, %u short prefixes, %u byte flips\n",
           accepted, rejected, sizes, flips);
    return 0;
}
