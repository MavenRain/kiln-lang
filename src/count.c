#include "build.h"

#include <stdio.h>
#include <string.h>

/* Count expressions are shared by presentation codes. Build only the
   expression when forming a type. No digit buffer belongs to a power. */
Count *decimal_count(Kernel *k, Position at, Text text)
{
    Count *count;
    while (text.len > 1 && text.data[0] == '0') {
        spend(k);
        ++text.data;
        --text.len;
    }
    if (text.len > DIGIT_BOUND)
        fault(k, at, "FINITE_DIGITS", "finite numeral exceeds 128 digits",
              "use a shorter numeral or a symbolic size");
    count = finite_space(k, sizeof(Count));
    count->form = DECIMAL;
    count->digits = text;
    return count;
}

Count *natural(Kernel *k, unsigned n)
{
    char *s = finite_space(k, 16);
    int len = snprintf(s, 16, "%u", n);
    return decimal_count(k, k->start, (Text){s, (size_t)len});
}

int decimal_less(Text x, Text y)
{
    return x.len < y.len || (x.len == y.len && memcmp(x.data, y.data, x.len) < 0);
}

static int is(Count *x, const char *word)
{
    return x->form == DECIMAL && named(x->digits, word);
}

Count *formula(Kernel *k, CountForm form, Count *a, Count *b)
{
    Count *c;
    if (form == TIMES && (is(a, "0") || is(b, "0")))
        return natural(k, 0);
    if ((form == PLUS && is(a, "0")) || (form == TIMES && is(a, "1")))
        return b;
    if ((form == PLUS && is(b, "0")) || (form == TIMES && is(b, "1")))
        return a;
    if ((form == SERIES && (is(a, "0") || is(b, "0"))) ||
        (form == POWER && (is(a, "1") || is(b, "0"))))
        return natural(k, 1);
    c = finite_space(k, sizeof(Count));
    c->form = form;
    c->a = a;
    c->b = b;
    return c;
}

int count_equal(Kernel *k, Count *a, Count *b)
{
    int same;
    if (a == b)
        return 1;
    if (a->form != b->form)
        return 0;
    enter(k);
    if (a->form == DECIMAL)
        same = text_same(a->digits, b->digits);
    else if (a->form == BUILD_SIZE)
        same = same_schema(k, a->trace, b->trace);
    else if (a->form == TRACE_SIZE)
        same = a->trace->bound == b->trace->bound &&
               !memcmp(a->trace->inputs, b->trace->inputs, TRACE_BOUND);
    else
        same = count_equal(k, a->a, b->a) && count_equal(k, a->b, b->b);
    leave(k);
    return same;
}

/* Four digits per limb keep every intermediate below 100000000.
   A result with no limbs marks overflow. Zero has one limb. */
enum { BASE = 10000, LIMBS = DIGIT_BOUND / 4 };
typedef struct {
    unsigned used, limb[LIMBS];
} Integer;

static Integer small(unsigned n)
{
    Integer value = {0};
    do {
        value.limb[value.used++] = n % BASE;
        n /= BASE;
    } while (n);
    return value;
}

static Integer read_digits(Kernel *k, Text digits)
{
    Integer x = {0};
    size_t i;
    for (i = 0; i < digits.len; ++i) {
        unsigned j = (unsigned)(digits.len - i - 1) / 4;
        spend(k);
        x.limb[j] = 10 * x.limb[j] + (digits.data[i] - '0');
    }
    x.used = (unsigned)(digits.len + 3) / 4;
    return x;
}

static Integer plus(Kernel *k, Integer a, Integer b)
{
    Integer r = {0};
    unsigned carry = 0, i;
    if (!a.used || !b.used)
        return r;
    r.used = a.used > b.used ? a.used : b.used;
    for (i = 0; i < r.used; ++i) {
        spend(k);
        carry += a.limb[i] + b.limb[i];
        r.limb[i] = carry % BASE;
        carry /= BASE;
    }
    if (carry) {
        if (i == LIMBS)
            return (Integer){0};
        r.limb[r.used++] = carry;
    }
    return r;
}

static Integer times(Kernel *k, Integer a, Integer b)
{
    Integer r = {0};
    unsigned i, j;
    if (!a.used || !b.used || a.used + b.used > LIMBS + 1)
        return r;
    r.used = a.used + b.used - 1;
    for (i = 0; i < a.used; ++i) {
        unsigned carry = 0;
        for (j = 0; j < b.used; ++j) {
            spend(k);
            carry += r.limb[i + j] + a.limb[i] * b.limb[j];
            r.limb[i + j] = carry % BASE;
            carry /= BASE;
        }
        if (carry) {
            if (i + j == LIMBS)
                return (Integer){0};
            r.limb[i + j] = carry;
            if (r.used == i + j)
                ++r.used;
        }
    }
    while (r.used > 1 && !r.limb[r.used - 1])
        --r.used;
    return r;
}

static Integer repeat(Kernel *k, CountForm form, Integer a, Integer b)
{
    unsigned n;
    Integer result = small(1);
    if (!a.used || !b.used)
        return (Integer){0};
    if (form == POWER) {
        if (a.used == 1 && a.limb[0] <= 1)
            return b.used == 1 && !b.limb[0] ? result : a;
        /* Even 2^426 needs more than 128 decimal digits. */
        if (b.used > 1 || b.limb[0] > 425)
            return (Integer){0};
        n = b.limb[0];
        while (n && a.used && result.used) {
            spend(k);
            if (n & 1)
                result = times(k, result, a);
            n >>= 1;
            if (n)
                a = times(k, a, a);
        }
        return a.used ? result : (Integer){0};
    }

    /* The upper index of a list series is a checked capacity. */
    if (a.used == 1 && a.limb[0] == 0)
        return result;
    if (a.used == 1 && a.limb[0] == 1)
        return plus(k, b, result);
    if (b.used > 1 || b.limb[0] > 425)
        return (Integer){0};
    for (n = b.limb[0]; n && result.used; --n) {
        spend(k);
        result = plus(k, times(k, result, a), small(1));
    }
    return result;
}

/* Count distinct normalized paths. Track the last segment as empty,
   ".", ".." or valid. Only a valid segment can precede a slash or
   end the path. Descend by depth to use the previous row at d-1. */
static Integer locations(Kernel *k)
{
    typedef struct { Integer empty, dot, parent, valid; } Row;
    Row state[BUILD_DEPTH];
    Integer zero = small(0), sum = zero;
    Integer all = small(BUILD_ALPHABET), other = small(BUILD_ALPHABET - 1);
    unsigned len, d;
    for (d = 0; d < BUILD_DEPTH; ++d)
        state[d] = (Row){zero, zero, zero, zero};
    state[0].empty = small(1);
    for (len = 1; len <= BUILD_TEXT; ++len) {
        for (d = BUILD_DEPTH; d > 0; --d) {
            Row *s = &state[d-1];
            Integer normal = times(k, all, plus(k, s->valid, s->parent));
            Integer short_prefix = times(k, other, plus(k, s->empty, s->dot));
            s->valid = plus(k, normal, short_prefix);
            s->parent = s->dot;
            s->dot = s->empty;
            s->empty = d == 1 ? zero : state[d-2].valid;
            sum = plus(k, sum, s->valid);
        }
    }
    return sum;
}

static Integer compute(Kernel *k, Count *count)
{
    Integer a, b, result;
    enter(k);
    if (count->form == DECIMAL) {
        result = read_digits(k, count->digits);
    } else if (count->form == LOC_SIZE) {
        result = locations(k);
    } else if (count->form == BUILD_SIZE) {
        /* Keep large constrained label families symbolic. */
        result = (Integer){0};
    } else if (count->form == TRACE_SIZE) {
        unsigned n = trace_size(k, count->trace);
        result = n ? small(n) : (Integer){0};
    } else {
        a = compute(k, count->a);
        b = compute(k, count->b);
        if (count->form == PLUS)
            result = plus(k, a, b);
        else if (count->form == TIMES)
            result = times(k, a, b);
        else
            result = repeat(k, count->form, a, b);
    }
    leave(k);
    return result;
}

Count *to_digits(Kernel *k, Position at, Count *count)
{
    Integer n = compute(k, count);
    char *out;
    unsigned len;
    if (!n.used)
        fault(k, at, "COUNT_LIMIT", "class count exceeds the conversion limit",
              "keep the count symbolic or reduce the capacity");
    out = finite_space(k, DIGIT_BOUND + 1);
    len = (unsigned)snprintf(out, DIGIT_BOUND + 1, "%u", n.limb[--n.used]);
    while (n.used) {
        spend(k);
        snprintf(out + len, 5, "%04u", n.limb[--n.used]);
        len += 4;
    }
    return decimal_count(k, at, (Text){out, len});
}
