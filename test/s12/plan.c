/* The S9 statement check of the repository, apart from the test names. It
   shows only that a base of a case is correct. It gives no expected value. */
#include "../../src/air_internal.h"
#include "plan.h"

const char *s9_check(const unsigned char *p, size_t n)
{
    static AirStatement s;
    AirShape shape;
    AirError e = air_decode(p, n, &s);
    if (!e)
        e = air_shape(&s, &shape);
    return e ? air_error(e) : NULL;
}
