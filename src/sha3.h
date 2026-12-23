#ifndef KILN_SHA3_H
#define KILN_SHA3_H

#include <stdint.h>
#include <stddef.h>

/* The zero value starts a new SHA3-256 stream. */
typedef struct {
    uint64_t lanes[25];
    unsigned offset;
} Sha3;

void sha3_feed(Sha3 *s, const void *input, size_t length);
void sha3_finish(Sha3 *s, char out[65]);
void sha3_256(char out[65], const void *input, size_t length);

#endif
