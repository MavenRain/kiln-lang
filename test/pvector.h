#ifndef KILN_TEST_PVECTOR_H
#define KILN_TEST_PVECTOR_H

#include "../src/proof.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

static int diagnostics = 2;

#define REQUIRE(c) do { if (!(c)) { \
    if (diagnostics != 2) dup2(diagnostics, 2); \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
    exit(1); \
} } while (0)

/* The component must emit no bytes on either stream, even on failure.
   Restore diagnostics before printing a test failure. */
typedef struct { int out, err, reader; } Silent;

static inline Silent silent(void)
{
    int fds[2];
    Silent io;
    REQUIRE(!fflush(NULL) && !pipe(fds));
    REQUIRE(fcntl(fds[1], F_SETFL, O_NONBLOCK) != -1);
    io.out = dup(1);
    io.err = dup(2);
    io.reader = fds[0];
    REQUIRE(io.out >= 0 && io.err >= 0);
    diagnostics = io.err;
    REQUIRE(dup2(fds[1],1) == 1 && dup2(fds[1],2) == 2 && !close(fds[1]));
    return io;
}

static inline void unheard(Silent io)
{
    char byte;
    REQUIRE(!fflush(NULL));
    REQUIRE(dup2(io.out,1) == 1 && dup2(io.err,2) == 2);
    diagnostics = 2;
    REQUIRE(!close(io.out) && !close(io.err));
    REQUIRE(read(io.reader,&byte,1) == 0 && !close(io.reader));
}

static inline ZkClaim instance(unsigned m)
{
    ZkClaim claim;
    unsigned i;
    claim.rows.n = m;
    claim.value.v = m * (m - 1) / 2 - 1;
    for (i = 0; i < 32; ++i)
        claim.context.bytes[i] = (unsigned char)i;
    return claim;
}

static inline ZkWitness witness(ZkFp *coeff, unsigned m)
{
    unsigned i;
    coeff[0].v = UINT64_C(18446744069414584320);
    for (i = 1; i < m; ++i)
        coeff[i].v = i;
    return (ZkWitness){coeff, {m}};
}

static inline ZkView view(const ZkProof *proof)
{
    return (ZkView){proof->bytes, proof->length};
}

static inline FILE *fixture(const char *dir, const char *name)
{
    char path[4096];
    int len = snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *fp;
    REQUIRE(len > 0 && (size_t)len < sizeof(path));
    fp = fopen(path, "rb");
    REQUIRE(fp);
    return fp;
}

static inline void done(FILE *fp)
{
    REQUIRE(fgetc(fp) == EOF && feof(fp) && !ferror(fp) && !fclose(fp));
}

static inline unsigned nibble(int c)
{
    REQUIRE((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
    return c <= '9' ? c - '0' : c - 'a' + 10;
}

static inline void hex(FILE *fp, unsigned char *out, size_t n)
{
    size_t i;
    for (i = 0; i < n; ++i) {
        unsigned hi = nibble(fgetc(fp));
        out[i] = (unsigned char)(hi * 16 + nibble(fgetc(fp)));
    }
}

static inline void vector(FILE *fp, const char *name,
                          const unsigned char *actual, size_t n)
{
    unsigned char expected[768];
    char kind[32];
    REQUIRE(n <= sizeof(expected));
    REQUIRE(fscanf(fp, "%31s", kind) == 1 && !strcmp(kind, name));
    REQUIRE(fgetc(fp) == ' ');
    hex(fp, expected, n);
    REQUIRE(fgetc(fp) == '\n');
    REQUIRE(!memcmp(expected, actual, n));
}

static inline void small_wire(const char *dir, const char *name, ZkProof *out)
{
    size_t i;
    FILE *fp = fixture(dir, name);
    out->length.n = 4276;
    for (i = 0; i < 4276; i += 32) {
        hex(fp, out->bytes + i, i + 32 < 4276 ? 32 : 4276 - i);
        REQUIRE(fgetc(fp) == '\n');
    }
    done(fp);
}

#endif
