/* Field, size and encoding checks independent of the FRI examples. */
#include "pvector.h"
#include "../src/proof_internal.h"
#include "../src/sha3.h"

static const uint64_t prime = UINT64_C(18446744069414584321);
static const uint64_t residues[] = {
    0, 1, 2, 7, 4294967295U, UINT64_C(4294967296),
    UINT64_C(0x8000000000000000), UINT64_C(0xfffffffeffffffff),
    UINT64_C(0xffffffff00000000), UINT64_C(0x0123456789abcdef)
};
static unsigned identities, points, splits, formats, vectors;
static ZkE poly[16384];

static void generator(void)
{
    static const unsigned factors[] = {2, 3, 5, 17, 257, 65537};
    ZkFp g = {7};
    unsigned i, j;
    uint64_t n = UINT64_C(1) << 32;
    REQUIRE(ZK_PRIME == prime && zk_pow(g, prime-1).v == 1);
    for (i = 0; i < 6; ++i) {
        unsigned f = factors[i];
        for (j = 2; j <= f / j; ++j)
            REQUIRE(f % j);
        if (i)
            n *= f;
        REQUIRE(zk_pow(g, (prime-1)/f).v != 1);
    }
    REQUIRE(n == prime-1);
    REQUIRE(zk_pow(g, (prime-1)/2).v == prime-1);
    REQUIRE(zk_pow(g, (prime-1)/128).v == UINT64_C(0xf80007ff08000001));
    REQUIRE(zk_pow(g, (prime-1)/16384).v == UINT64_C(0xe0ee099310bba1e2));
    vectors += 2;
}

static void operations(FILE *fp)
{
    unsigned i, j, k;
    ZkE zero = {{0}, {0}}, one = {{1}, {0}}, u = {{0}, {1}}, out;
    ZkFp inv;
    unsigned char rec[64], bytes[16];
    REQUIRE(zk_equal(zk_mul(u,u), (ZkE){{7},{0}}));
    REQUIRE(!zk_inv(zero.a, &inv) && !zk_einv(zero, &out));
    REQUIRE(!zk_inv((ZkFp){prime}, &inv));
    REQUIRE(!zk_einv((ZkE){{0},{prime}}, &out));
    for (i = 0; i < 10; ++i) {
        ZkFp a = {residues[i]}, b = {residues[(i+5)%10]};
        ZkE x = {a,b}, y = {b,{7}};
        zk_encode_f(rec, zk_fadd(a,b));
        zk_encode_f(rec+8, zk_fsub(a,b));
        zk_encode_f(rec+16, zk_fmul(a,b));
        inv.v = 0;
        REQUIRE(zk_inv(a, &inv) == (a.v != 0));
        zk_encode_f(rec+24, inv);
        zk_encode_e(rec+32, zk_mul(x,y));
        REQUIRE(zk_einv(x, &out));
        zk_encode_e(rec+48, out);
        vector(fp, "field", rec, 64);
        ++vectors;
        REQUIRE(zk_equal(zk_mul(x,out), one));
        zk_encode_e(bytes,x);
        REQUIRE(zk_decode_e(bytes, &out) && zk_equal(out,x));
        for (k = 0; k < 8; ++k) {
            REQUIRE(bytes[k] == (unsigned char)(a.v >> (8*k)));
            REQUIRE(bytes[8+k] == (unsigned char)(b.v >> (8*k)));
        }
        ++formats;
        for (j = 0; j < 10; ++j) {
            ZkFp c = {residues[j]};
            ZkE v = {c,a};
            for (k = 0; k < 10; ++k) {
                ZkE z = {{residues[k]}, c};
                REQUIRE(zk_equal(zk_add(x,v),zk_add(v,x)));
                REQUIRE(zk_equal(zk_sub(zk_add(x,v),v),x));
                REQUIRE(zk_equal(zk_mul(x,v),zk_mul(v,x)));
                REQUIRE(zk_equal(zk_mul(zk_mul(x,v),z),zk_mul(x,zk_mul(v,z))));
                REQUIRE(zk_equal(zk_mul(x,zk_add(v,z)),
                                 zk_add(zk_mul(x,v),zk_mul(x,z))));
                ++identities;
            }
        }
    }
    memset(bytes, 255, 16);
    REQUIRE(!zk_decode_f(bytes,&inv) && !zk_decode_e(bytes,&out));
    memset(bytes, 0, 12);
    bytes[8] = 1;
    REQUIRE(!zk_decode_e(bytes,&out));
    bytes[8] = 0;
    REQUIRE(zk_decode_e(bytes,&out) && out.b.v == prime-1);
    formats += 4;
}

/* Cross-check full width products with a bit loop. Its only arithmetic
   step uses the distance to p. The operands cover all carry patterns
   reached by this fixed sequence and the ten chosen edge values. */
static uint64_t by_bits(uint64_t x, uint64_t y)
{
    uint64_t a = 0;
    while (y) {
        if (y & 1)
            a = a < prime-x ? a+x : a-(prime-x);
        y >>= 1;
        x = x < prime-x ? x+x : x-(prime-x);
    }
    return a;
}

static uint64_t word(uint64_t *v)
{
    *v = *v * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
    return *v >= prime ? *v-prime : *v;
}

static void products(void)
{
    unsigned i;
    uint64_t state = 1;
    for (i = 0; i < 65636; ++i) {
        ZkFp a, b;
        a.v = i < 100 ? residues[i/10] : word(&state);
        b.v = i < 100 ? residues[i%10] : word(&state);
        REQUIRE(zk_fmul(a,b).v == by_bits(a.v,b.v));
    }
}

static void hashes(FILE *fp, const char *dir)
{
    static const int counts[] = {0, 1, 2, 135, 136, 137, 271, 272, 273};
    static const char lower[] = "0123456789abcdef";
    unsigned char message[273], expected[32];
    unsigned i;
    FILE *nist = fixture(dir, "nist.kat");
    for (i = 0; i < 9; ++i) {
        int j, n = counts[i];
        ZkDigest h;
        if (i < 5) {
            REQUIRE(fscanf(nist, "%d", &j) == 1 && j == n && fgetc(nist) == ' ');
            hex(nist, message, n ? n : 1);
            REQUIRE(fgetc(nist) == ' ');
            hex(nist, expected, 32);
            REQUIRE(fgetc(nist) == '\n');
        } else {
            for (j = 0; j < n; ++j)
                message[j] = (unsigned char)(13*j + 17);
            REQUIRE(fgetc(fp) == 'r' && fgetc(fp) == 'a' && fgetc(fp) == 'w');
            REQUIRE(fgetc(fp) == ' ');
            hex(fp, expected, 32);
            REQUIRE(fgetc(fp) == '\n');
        }
        h = zk_raw_hash(message, (ZkLength){(size_t)n});
        REQUIRE(!memcmp(h.bytes, expected, 32));
        ++vectors;
        for (j = 0; j <= n; ++j) {
            Sha3 s = {0};
            char actual[65];
            int k;
            sha3_feed(&s, message, j);
            sha3_feed(&s, message+j, n-j);
            sha3_finish(&s, actual);
            for (k = 0; k < 32; ++k) {
                REQUIRE(actual[2*k] == lower[expected[k] >> 4]);
                REQUIRE(actual[2*k+1] == lower[expected[k] & 15]);
            }
            REQUIRE(!actual[64]);
            ++splits;
        }
    }
    done(nist);
}

static void sizing(void)
{
    ZkLength len;
    ZkShape shape;
    unsigned m;
    REQUIRE(zk_size(10,3,4,22,&len) && len.n == 22);
    REQUIRE(!zk_size(10,3,4,21,&len) && !zk_size(10,0,1,9,&len));
    REQUIRE(!zk_size(0,1,0,SIZE_MAX,&len));
    REQUIRE(!zk_size(1,SIZE_MAX,1,SIZE_MAX,&len));
    REQUIRE(!zk_size(0,SIZE_MAX/2+1,2,SIZE_MAX,&len));
    REQUIRE(zk_size(1,SIZE_MAX/2,2,SIZE_MAX,&len) && len.n == SIZE_MAX);
    for (m = 0; m <= 1025; ++m) {
        int ok = m >= 8 && m <= 1024 && !(m & (m-1));
        REQUIRE(zk_domain((ZkRows){m}, &shape) == ok);
    }
    REQUIRE(!zk_domain((ZkRows){UINT32_MAX}, &shape));
    REQUIRE(zk_domain((ZkRows){8}, &shape));
    REQUIRE(shape.proof.n == 4276 && shape.entropy.n == 10240);
    REQUIRE(zk_domain((ZkRows){1024}, &shape));
    REQUIRE(shape.proof.n == 763860 && shape.entropy.n == 1375744);
    REQUIRE(shape.points.n == 16384 && shape.degree.n == 2048);
    REQUIRE(shape.rounds.n == 11 && shape.queries.n == 192);
    REQUIRE(shape.proof.n == ZK_PROOF_CAP && shape.entropy.n == ZK_RANDOM_CAP);
}

static void domains(void)
{
    unsigned m;
    ZkShape shape;
    ZkFp bad;
    for (m = 8; m <= 1024; m *= 2) {
        unsigned i, j, n, before = points;
        ZkFp omega, x = {7};
        REQUIRE(zk_domain((ZkRows){m}, &shape));
        n = 16*m;
        REQUIRE(shape.points.n == n && shape.degree.n == 2*m);
        REQUIRE(1U << shape.rounds.n == 2*m);
        REQUIRE(shape.queries.n == (m < 384 ? m/2 : 192));
        omega = zk_pow(x, (prime-1)/n);
        for (j = 0; j < shape.rounds.n; ++j) {
            ZkRound r = {j};
            ZkFp a = x, b;
            REQUIRE(!zk_point(&shape,r,(ZkIndex){n},&b));
            for (i = 0; i < n; ++i) {
                REQUIRE(zk_point(&shape,r,(ZkIndex){i},&b) && b.v == a.v && a.v);
                if (!j)
                    REQUIRE(zk_pow(a,m).v != 1);
                if (i < n/2) {
                    REQUIRE(zk_point(&shape,r,(ZkIndex){i+n/2},&b));
                    REQUIRE(zk_fadd(a,b).v == 0);
                }
                if (j+1 < shape.rounds.n) {
                    REQUIRE(zk_point(&shape,(ZkRound){j+1},(ZkIndex){i%(n/2)},&b));
                    REQUIRE(zk_fmul(a,a).v == b.v);
                }
                a = zk_fmul(a,omega);
                ++points;
            }
            REQUIRE(a.v == x.v);
            x = zk_fmul(x,x);
            omega = zk_fmul(omega,omega);
            n /= 2;
        }
        /* Count N, N/2, ..., 16. The eight final points have no tree. */
        REQUIRE(n == 8 && points - before == 2*(16*m-8));
        REQUIRE(!zk_point(&shape,(ZkRound){j},(ZkIndex){0},&bad));
        for (i = 0; i < 2*m; ++i)
            poly[i] = (ZkE){{i == 1}, {i == 2*m-1}};
        REQUIRE(zk_transform(&shape, poly, (ZkPoints){16*m}));
        for (i = 0; i < 16*m; ++i) {
            REQUIRE(zk_point(&shape,(ZkRound){0},(ZkIndex){i},&x));
            REQUIRE(poly[i].a.v == x.v && poly[i].b.v == zk_pow(x,2*m-1).v);
        }
    }
    poly[2047].a.v = prime;
    REQUIRE(!zk_transform(&shape, poly, (ZkPoints){16384}));
    REQUIRE(poly[2047].a.v == prime);
    poly[2047].a.v = 0;
    poly[2047].b.v = UINT64_MAX;
    REQUIRE(!zk_transform(&shape, poly, (ZkPoints){16384}));
    poly[2047].b.v = 0;
    REQUIRE(!zk_point(&shape,(ZkRound){UINT32_MAX},(ZkIndex){0},&bad));
    REQUIRE(!zk_point(&shape,(ZkRound){0},(ZkIndex){UINT32_MAX},&bad));
    REQUIRE(!zk_transform(&shape, poly, (ZkPoints){16383}));
    REQUIRE(!zk_transform(&shape, poly, (ZkPoints){16385}));
    shape.points.n = 16385;
    REQUIRE(!zk_transform(&shape, poly, (ZkPoints){16385}));
    REQUIRE(!zk_point(&shape, (ZkRound){0}, (ZkIndex){8193}, &bad));
}

void field_checks(FILE *fp, const char *dir)
{
    generator();
    operations(fp);
    products();
    hashes(fp, dir);
    sizing();
    domains();
    REQUIRE(identities == 1000 && vectors == 21 && points == 65152);
    REQUIRE(formats == 14 && splits == 1236);
    puts("s8 products: 65636 bit comparisons");
    printf("s8 field: %u vectors, %u identities, %u encodings, %u points, %u splits\n",
           vectors, identities, formats, points, splits);
}
