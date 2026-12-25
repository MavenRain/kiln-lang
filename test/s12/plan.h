#ifndef KILN_S12_PLAN_H
#define KILN_S12_PLAN_H

#include <stddef.h>

/* NULL if the S9 check accepts the statement, or its AIR code. */
const char *s9_check(const unsigned char *p, size_t n);

#endif
