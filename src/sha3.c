/* SHA3-256, FIPS 202. Lane (x,y) has index x + 5*y. */
#include "sha3.h"

static uint64_t rotate(uint64_t a, unsigned n)
{
    return n ? (a << n) | (a >> (64 - n)) : a;
}

static void permute(uint64_t a[25])
{
    static const uint64_t rc[24] = {
        0x0000000000000001ULL, 0x0000000000008082ULL, 0x800000000000808aULL,
        0x8000000080008000ULL, 0x000000000000808bULL, 0x0000000080000001ULL,
        0x8000000080008081ULL, 0x8000000000008009ULL, 0x000000000000008aULL,
        0x0000000000000088ULL, 0x0000000080008009ULL, 0x000000008000000aULL,
        0x000000008000808bULL, 0x800000000000008bULL, 0x8000000000008089ULL,
        0x8000000000008003ULL, 0x8000000000008002ULL, 0x8000000000000080ULL,
        0x000000000000800aULL, 0x800000008000000aULL, 0x8000000080008081ULL,
        0x8000000000008080ULL, 0x0000000080000001ULL, 0x8000000080008008ULL
    };
    static const unsigned offset[25] = {
         0,  1, 62, 28, 27, 36, 44,  6, 55, 20,  3, 10, 43,
        25, 39, 41, 45, 15, 21,  8, 18,  2, 61, 56, 14
    };
    uint64_t c[5], b[25];
    unsigned r, x, y;
    for (r = 0; r < 24; ++r) {
        for (x = 0; x < 5; ++x)
            c[x] = a[x] ^ a[x+5] ^ a[x+10] ^ a[x+15] ^ a[x+20];
        for (x = 0; x < 5; ++x) {
            uint64_t d = c[(x+4)%5] ^ rotate(c[(x+1)%5], 1);
            for (y = 0; y < 5; ++y) {
                unsigned i = x + 5*y;
                b[y + 5*((2*x + 3*y)%5)] = rotate(a[i] ^ d, offset[i]);
            }
        }
        for (y = 0; y < 25; y += 5)
            for (x = 0; x < 5; ++x)
                a[y+x] = b[y+x] ^ (~b[y+(x+1)%5] & b[y+(x+2)%5]);
        a[0] ^= rc[r];
    }
}

void sha3_feed(Sha3 *s, const void *input, size_t length)
{
    const unsigned char *p = input;
    uint64_t *a = s->lanes;
    unsigned i = s->offset;
    while (length) {
        a[i / 8] ^= (uint64_t)*p++ << (8 * (i % 8));
        --length;
        if (++i == 136) {
            permute(a);
            i = 0;
        }
    }
    s->offset = i;
}

void sha3_finish(Sha3 *s, char out[65])
{
    static const char hex[] = "0123456789abcdef";
    uint64_t *a = s->lanes;
    unsigned i = s->offset;
    a[i / 8] ^= (uint64_t)6 << (8 * (i % 8));
    a[16] ^= (uint64_t)1 << 63;
    permute(a);
    for (i = 0; i < 32; ++i) {
        unsigned char byte = (unsigned char)(a[i / 8] >> (8 * (i % 8)));
        out[2*i] = hex[byte >> 4];
        out[2*i+1] = hex[byte & 15];
    }
    out[64] = 0;
}

void sha3_256(char out[65], const void *input, size_t length)
{
    Sha3 s = {0};
    sha3_feed(&s, input, length);
    sha3_finish(&s, out);
}
