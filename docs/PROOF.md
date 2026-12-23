# Masked FRI components (S8)

This is a C99 component test of a masked Reed-Solomon word, its
commitment and a value at 1. A caller supplies a public claim and
checks against a specific initial root. It can check a proof without
the prover, its input, a tape or a file tree. The component is
experimental. It has no direct Kiln command. The
[S9 host commands](AIR.md#local-streams) use a separate multi-column
protocol. See [sources and limits](PROOF-SOURCES.md)
before interpreting a result. The [test guide](PROOF-TESTS.md)
gives the C call, input recipes and expected decisions.

A successful check tests proximity. It does not certify every cell
of an arbitrary word. It says nothing about the execution of a
build, a cache or a tool. [S9](AIR.md) adds a bounded AIR,
LogUp and a host interface. It shares field operations, hashes
and the fold equation. Keep the two headers, domains, query
counts, memory limits and tests distinct.
S12 needs one proof per run and links to
previous proofs. The [build laws](DESIGN.md#6-build-laws-r6) and
their assumptions stay in effect.

## Instance and fields

Use a public row count m, a public value v in K and exactly 32
public context bytes. The caller chooses the context before the
commitment. Include an independent session identifier there when
freshness is needed. The expected root is a separate 32-byte
commitment. Never trust a root just because it is in a proof.

K is the prime field with p = 18446744069414584321 elements.
Store one residue in a uint64_t. Encode it in eight bytes, least
significant first. Reject p through 2^64 - 1. Do not reduce a
received value. E is K[u]/(u^2 - 7). Encode a + b*u as a then b,
16 bytes. Use (a - b*u)/(a^2 - 7*b^2) for the inverse. Refuse
division by zero. The base tests check a primality certificate
and the order of 7 using
`p - 1 = 2^32 * 3 * 5 * 17 * 257 * 65537`.
The distinct factors are prime by trial division. Check
7^(p-1) = 1 and 7^((p-1)/f) != 1 for each factor f. Thus the
order is p-1, which forces primality. In particular 7 is a
nonsquare. This does not assume that discrete logs are hard.

Set d = 2m, N = 8d, r = log2(d), q = min(m/2,192).
Accept powers of two m from 8 through 1024. A smaller case is
for testing. These are bounds for one component. They set no
limit on the number of Kiln actions.

| Variable | Meaning | Minimum | Maximum | First high excess |
| --- | --- | ---: | ---: | ---: |
| m | Base coefficients | 8 | 1024 | 1025 |
| d | Strict degree bound | 16 | 2048 | 2049 |
| N | Domain size | 128 | 16384 | 16385 |
| r | Folds | 4 | 11 | 12 |
| q | Queries with replacement | 4 | 192 | 193 |
| N/2 | Pairs in the first tree | 64 | 8192 | 8193 |
| r+2 | Siblings in the first path | 6 | 13 | 14 |

The private input is m coefficients of w in K in ascending
degree order. Keep leading zero coefficients. Require w(1) = v.
Let H be the order m subgroup of K*. The witness values are w
on H. Let omega = 7^((p-1)/N). The ordered evaluation points
are 7 * omega^i, 0 <= i < N. This coset is disjoint from H.
After j folds the point at i is
`x(j,i) = 7^(2^j) * omega^(i*2^j)` and N_j = N/2^j.
The second half of each domain negates the first half.
Squaring a point gives its next point, with the index reduced
modulo N_(j+1). All points are nonzero.

## Prover

1. Draw m independent uniform K coefficients of b. Set
   `W = w + (X^m - 1) b`. This preserves the values on H.
   Draw an independent R in E[X] of degree less than d, all
   d coefficients uniform. Evaluate W and R on the initial coset.
   Commit to their pairs in tree 0. Commit before sampling lambda.
2. Get lambda in E from the transcript. On the initial domain use
   `Q(x) = (W(x) - v)/(x - 1)` and
   `F_0(x) = R(x) + lambda W(x) + lambda^2 Q(x)`.
   The honest Q is a polynomial of degree less than d-1. The
   common test uses degree less than d for R, W and Q. The
   verifier derives F_0 from the first authenticated pair.
3. For j from 0 to r-1 take the round challenge a_j in E.
   At each index i below N_j/2 let x = x(j,i), A = F_j(x)
   and B = F_j(-x). Compute
   `F_(j+1)(x^2) = (A+B)/2 + a_j (A-B)/(2x)`.
   This combines even and odd coefficients and halves the strict
   degree bound. Commit the next layer before its challenge.
   Stop after the fold from degree less than 2. Require all
   eight last evaluations to be equal. Send just the constant.
4. Bind the constant before choosing queries. For each query
   send the paths below. No other evaluations are public.
   The prover gives the first root and a complete proof only on
   success. On failure give no prefix, set the output size to
   zero and clear the output root. Discard all private scratch.

## Bytes and transcript

A number is a four-byte unsigned little-endian integer unless
its type fixes another width. Use no terminator or padding in
a byte string. A digest is 32 raw bytes, in SHA3 output order.
Use `H(t,P) = SHA3-256("KZP1" || byte(t) || size(P) || P)`.
The length is the byte count of P. Each tag fixes all its fields.
No text, host word, struct layout or hex digits enter the hash.
The content hash interface still gives lower case hex. Only the
proof adapter converts that result to raw bytes. See the
[store](STORE.md#content) and [key](RUN.md#keys) formats.

The 68-byte header contains `KILNFRI1` (eight ASCII bytes),
m, d, N, r, q, the context and v, in that order. A table row
below gives the tag and the complete payload P in field order.
In a tree, i always counts from zero at its own level. In
tree j, put the pair for i and i + N_j/2 at leaf i. A pair in
tree 0 contains W(x), W(-x), R(x), R(-x), in that order (48
bytes). The other pairs contain F_j(x), F_j(-x) (32 bytes).
Add a separate 64-byte random salt to each leaf. A parent has
height h, from 1 just above the leaves through log2(N_j/2).
Its children have indices 2i and 2i+1. The root index is zero.

| Tag | Payload | Use |
| ---: | --- | --- |
| 1 | N, 0, i, first pair, salt | Initial leaf |
| 2 | N, j, i, folded pair, salt | Later leaf |
| 3 | N, j, h, i, left digest, right digest | Parent |
| 4 | header | Initial state |
| 5 | state, j, root of tree j | Bind root |
| 6 | state, 0, attempt | Batch challenge |
| 7 | state, j, attempt | Fold challenge |
| 8 | state, constant in E | Seal |
| 9 | seal, query number | Query digest |

Start with tag 4. In each round j bind the root with tag 5.
Only in round 0 take tag 6 next. Then take tag 7. Each accepted
hash replaces the state. For tags 6 and 7 try attempt numbers
0 through 7 with the same prior state. Accept the first digest
whose first 16 bytes decode to E. Use that element, including
zero, and retain the entire 32-byte digest as state. If none
fits, refuse. This is rejection sampling. There is no reduction
modulo p of a sampled word. Use tag 8 after the last challenge.
For query number t = 0 through q-1 take the low log2(N/2) bits
of the first little-endian word of tag 9. Never sort, skip or
deduplicate. Repeated positions give the same opening.

## Proof order and verification

1. Read the header, r roots in increasing order, the constant
   and the seal. Require the expected dimensions, context, v
   and initial root. Derive all challenges and check the seal.
2. Read q sequences in query order. Within each sequence read
   one record per tree in round order. Each has j, i, the pair,
   the salt and exactly log2(N_j/2) sibling digests from bottom
   to top. Start at the derived pair index for tree 0. In
   tree j > 0 the expected point index is the previous pair
   index. Reduce it modulo N_j/2 to find the pair index.
3. Verify each leaf and its whole path before using its values.
   At an even index the current hash is on the left. At an odd
   index it is on the right. Shift the index right by one at
   each level. Require the resulting root. For j > 0 require
   the selected half of the pair to equal the preceding fold.
   Compute the next fold with x at the lower index. Require
   the last fold to equal the constant. Do this for every query.
4. Accept only after the last byte and last comparison. Verification
   is deterministic and consumes no entropy. The same proof can
   be checked again under the identical claim and root. A changed
   context must fail. S8 has no record of used sessions. Enforcing
   one use of a run identifier and checking links belong to S12.

Only the header, roots, final constant, seal and ordered records
are sent. Keep the original coefficients, both random polynomials,
unopened leaves and salts, random source and working arrays private.
An opening discloses its salt. Never disclose a seed.

## Entropy and storage

Use a fresh operating system random source for each production
call. Read 64 bytes at a time. For each base coefficient take
the first canonical one of the eight little-endian words in its
block. Refuse the whole call if all eight fail. Read b first in
coefficient order, then R in coefficient order, real part first.
Then use one whole block per salt, in tree and leaf order.
Require a complete read on every call. Fail closed on a missing
source, short read, read error or close error. Reproducible tapes
are for C tests only. They supply these same blocks. Never reuse
a mask or salt across proofs. Repeating verification uses no
private data.

Let B = 116 + 32r. The constant and seal end at B. One query
uses `16 + 104r + 32r(r+5)/2` bytes. The extra 16 bytes are
in the initial pair. The path depths run from r+2 down to 3.
The exact proof length is B plus q times this query size.
It ranges from 4276 to 763860 bytes. Reject 763861. Require the
exact length even below the cap. Validate m and its power of two
before scaling or shifting. Recompute all other counts. Check
`base <= cap` and `count <= (cap-base)/unit` for a positive
unit before a size calculation. Check the remaining bytes before
advancing a cursor. A hostile field or length cannot select an
allocation size or an unchecked shift.

There are N-8 pair leaves in all trees, at most 16376.
The last eight points need no tree. The source supplies
`64*(5m+N-8)` bytes, from 10240 through 1375744. Refuse a
test tape one byte short or long. No loop can ask for another
block after a fault. A challenge has eight attempts. Refuse
exhaustion without drawing a ninth.

| Prover scratch | Entries reserved | Bytes |
| --- | ---: | ---: |
| W | 16384 K | 131072 |
| R | 16384 E | 262144 |
| Fold layers including F_0 | 32768 E | 524288 |
| Salts | 16384 | 1048576 |
| Hash trees including index zero in each | 32768 | 1048576 |
| Total | One fixed allocation | 3014656 |

Charge a further 65536 bytes for the nonrecursive C stack per
call. Include the small state, roots, challenges, path, field
temporaries and hash state in that charge. Verification uses
only the stack. Keep the caller's at most 8192 witness bytes,
763860 proof bytes, claim, root and result length separate.
No stack use depends on m. Check the layout at compile time and
sample the stack in the native tests. The stack charge assumes
the tested TinyCC ABI. Count host library, allocator and process
overhead separately. A C size check alone cannot bound process
residency or the time of a host call.

Use two radix-2 transforms of N entries, at most 14 stages each,
and r linear folding passes on success. The prover builds at most
32741 tree hashes. The verifier uses at most 19008 tree hashes.
Each side uses at most 301 transcript hashes, including retries
and queries. Exponents use at most 64 squarings. No search is
unbounded. Use a 60 second measurement budget per largest
production or verification call on the test host. Measure time
separately from the 14400 second build gate. No hard real-time
claim applies.

## What is hidden

Here is the argument for the public-coin oracle protocol. Fix
m, v and context. Take honest, independent verifier coins, before
any hash transform. Treat a pair as two openings, even though
there is one authentication path. At most 2q distinct initial
points occur and 2q <= m. On those points the map from b to
its evaluations has full row rank by interpolation. None is in H,
so scaling by X^m-1 keeps full row rank. Thus the opened W values
are uniform in K, with the same answer at repeated positions.
The public v is fixed already. It consumes no extra evaluation
outside H. The verifier requests no other value of w.

For each fixed lambda and W, adding an independent uniform R
of degree less than d makes F_0 a uniform polynomial in E of
degree less than d, independent of W. A simulator can first
draw that polynomial. It can compute all folds and the final
constant from it. Draw one independent W value at each distinct
opened point. Obtain Q there from v, then use
`R = F_0 - lambda W - lambda^2 Q` at each such point. This
generates the joint answers, including the correlations with R,
all folded pairs and the final constant. The extra mask matters
even if every single opening of W looks random. Folding W alone
can remove too many degrees of freedom.

This argument is for oracle answers with the stated query
budget. It does not simulate roots and paths conditional on a
given external root. A transfer needs a hiding commitment with
private paths, sound binding, correctly programmed challenges
and the [transform hypotheses](PROOF-SOURCES.md#what-the-transform-needs).
Independent salts guard even an unopened sibling of a public
pair. The programmable oracle proof for this exact format is
missing. More queries, several transcripts from one commitment,
extra evaluations, or auxiliary AIR data need a new count and
argument. The code makes no side-channel claim. Timing, memory
inspection, tool outputs and host logs are outside this model.

## Conditional soundness

Use the [FRI analysis](PROOF-SOURCES.md#low-degree-and-masking)
at rate 1/8. For fixed words on the domain, use relative distance
delta = 3/8, strictly below the unique decoding radius 7/16.
Changing variables from X to 7X takes the domain to a subgroup
and scales the odd part of each fold by a fixed nonzero factor.
A uniform challenge stays uniform. A uniform query of a point
induces a uniform pair. The pair check is the same for both signs.

For the ideal protocol, if one of R, W and Q is delta-far, the
powers batching bound in Lemma 5.10 gives 2N/|E|. Corollary 5.5
gives at most N/|E| for the individual fold term. The query
term is (1-delta)^q for independent queries with replacement.
Use the maximum for the round-by-round comparison, subject to
the stated model. If W and Q each agree with degree less than d
polynomials on more than 5/8 of the domain, the two good sets
intersect in more than N/4 points. There the decoded polynomials
satisfy `W - v = (X-1) Q`. Both sides have degree at most d.
Since N/4 > d, they agree identically and the decoded W has
value v at 1. This is a claim about the nearby polynomial.

At the largest size (5/8)^192 is below 2^-130, but
`2N / p^2` is greater than 2^-113. A small test size has
still fewer queries. Even the ideal bounds do not establish the
128 classical bit target. The QROM loss, rejection and abort
events, exact chain and proof system composition need separate
analysis. A 256-bit digest alone supplies no such bound.

## First error and test contract

Return one ZkStatus. A failure has no public value. Process
invalid inputs in the following order within each operation.
Do not parse a proof with a size supplied by the proof itself.

| Check | Status on failure |
| --- | --- |
| Required argument and usable buffer | ZK_ARGUMENT |
| Public m, witness count or domain shape | ZK_SIZE |
| Public or private scalar outside K | ZK_FIELD |
| Private evaluation at 1 differs from v | ZK_CLAIM |
| Workspace unavailable | ZK_SPACE |
| Source unavailable, incomplete, excessive or exhausted | ZK_RANDOM |
| Proof shorter or longer than the derived size | ZK_SHORT or ZK_TRAILING |
| Magic | ZK_FORMAT |
| Header dimensions, including redundant fields | ZK_SIZE |
| Context or canonical v differs from the claim | ZK_PUBLIC |
| Initial root differs from the expected root | ZK_COMMITMENT |
| Noncanonical field while reading constant or pair | ZK_FIELD |
| No canonical challenge in eight attempts | ZK_CHALLENGE |
| Seal differs after replay | ZK_TRANSCRIPT |
| Wrong round or index | ZK_ORDER |
| Opening fails authentication | ZK_OPENING |
| Previous fold differs from a checked pair member | ZK_FOLD |
| Last fold differs from the constant | ZK_FINAL |
| All checks complete | ZK_OK |

A noncanonical header v gives ZK_FIELD before comparing v.
At the arithmetic interface use failure for an inverse of zero,
a malformed field encoding, an unsupported domain, a bad index
or a size calculation outside its cap. Keep internal operands
canonical. Check shape and field values before a transform.
No new Kiln diagnostic is needed. Keep the old one-line JSON,
standard error, exit, positions, hints and checked prefix.

Use TinyCC with C99, -Wall and -Werror. Compare independent
vectors for K and E, roots of unity, polynomial values, bytes,
raw and framed hashes, tree levels, paths, challenges, folds
and the final decision. Use a separate coefficient calculation
and hash implementation to prepare the fixed answers. Test
the verifier on those bytes without calling the prover first.
Compare the prover to the reference before a round trip.

Check every m, the exact length and first excess of every
quantity, zero and maximum residues, all shorter lengths of
the minimum proof, extra bytes, swapped pairs and paths,
altered public fields, claims, roots, messages and salts.
Include messages with valid hashes but false algebra. Exercise
both signs and repeated positions. Test the failure of the
random source and of challenge sampling. Test fresh generation
as well as fixed tapes. Inspect output size and memory. A
difference between two proofs is no evidence of zero knowledge.
Keep vector, internal identity, parser, positive proof and
negative case counts separate.
