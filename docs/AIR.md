# Bounded proofs of Kiln steps

This is the S9 specification. See [sources](AIR-SOURCES.md),
[tests](AIR-TESTS.md) and [the polynomial component](PROOF.md).
The S8 proof format,
limits, value at 1 and external commitment interface stay unchanged.

## Relation

Fix a checked, closed graph and an eligible initial cache snapshot.
The claim is existence of a successful traversal, with the specified
source commitment, tools, worker count k, decisions and result
commitment. Every active representative must finish. Each input is
a source or the output of the right producer in this traversal.
Each logical miss has a supplied successful tool result. The
checker constrains the exact action key, the decision on the
committed table, the order and the output binding.

The owner supplies the expected public input independently. It
must name the intended checked plan, snapshot and responses.
Checking a self-selected root cannot select the owner's build.
The host attests the initial inventory of eligible successes,
completeness at that instant, bytes on disk, availability, tool
images, process starts, success, equal repeat results and atomic
publication. These facts need separate host checks. The proof
checks consistency with the commitments. It cannot establish A1,
A2, a wall clock history or the correctness of a compiler.
Use common successful choices in clean comparisons. A1 alone
does not supply A2.

Use all the S5 caps. There are at most eight slots, eight workers,
16 arguments, eight bindings and eight outputs per action. This
profile has at most eight distinct source locations, eight eligible
entries and 2048 rows including padding. All requested sources,
including candidates, must be present. A discovery result may
select any subset of distinct candidate paths. As in the stage
reader, select only the first candidate for a repeated path. Keep
all occurrences in the snapshot. A pack is an ordered source
read. Keep the S7 package checks on the host. Repeats in one
logical visit are sequential and share its lane. Do not use this
relation for incomplete runs, unavailable candidates or a cache
that can change its eligible set during the attempt. Never drop
an older eligible entry to fit a bound.

The declaration is `prove name : Graph n k := expression`. It
requires the same checked, closed graph as a target and compiles
the bounded relation. It has no launch authority. Add exactly the
padded row count after the whole declaration checks. It supplies
no proof, law or test count. Recheck the circuit on replay and on
updates. The API and host command require the checked plan and
a private witness to make a proof. S12 owns durable proof files,
session links, replay rejection, aggregation, MCP and HTTP. The MCP
tool `verify` and the HTTP route `POST /v1/verify` are built.
Aggregation is not built.

## Encodings

Use unsigned little-endian 32-bit counts and flags, except where
a byte or a field element is specified. H is SHA3-256. Four-byte
tags below are literal ASCII without a terminator. Concatenate
fields in the order shown. Digests are raw 32 bytes except in
the existing command and key formats. No C object is serialized.
Use exactly the announced length. Refuse trailing data.

The public plan encoding P starts with KILNPLN1, capacity,
worker cap, count and actual workers. For every slot in order
give the raw tool digest and the following canonical command.
Text is a length and that many bytes. A location is a source bit
as a word and the path as text. The command has text
kiln-command-v1, tool path text, determinism bit, cwd location,
seconds, stdout and stderr limits, binding count, each name and
value text in declared order, argument count, each kind and
location, output count and the destinations. Kinds 0 through 4
are literal, read, write, discover and pack. Literal locations
have source 0. In P replace every literal and environment value
payload by zero bytes. Keep the lengths. All other bytes are
public. Check the caps and reconstruct the graph, including
first slots, owners, dependencies, ranks and aliases. Aliases
share one full command. The checked caller must supply the same
full rule for every alias. A redaction cannot make two different
checked rules with competing outputs valid.

The statement is KILNAIR1, P, mode, force, repeat check, then
eight pairs of decision and found mask in slot order, then the
four roots plan, source, cache and D. Flags are 0 or 1. Mode 0
uses digest witnesses. Mode 1 proves file hashing. An inactive
slot, including an alias, has pair (0,0). Each representative
has decision 1 for a hit, 2 for one successful start or 3 for
two equal successful starts. The last applies on a miss with
the repeat check, including a volatile tool. The found mask
indexes the ordered reads, including candidates. Check every
mask against its candidates. Only a candidate sets a bit, so the
mask of an action with no candidate is 0. These pairs form O.
Thus O reveals hits, starts, repeats and discovery choices. It
contains no key, private byte, output digest, cache index or
visit order.
The plan reveals paths, limits, sizes of secret arguments, tools,
graph structure and k. Equality of reused public roots is visible.

Take separate private 32-byte blinders p, s, c and d for the
four commitments. Preserve a blinder only as part of opening the
same input commitment. Use fresh high-entropy values for new
commitments. They are distinct from the prover coins. The files
are in first read order of distinct source locations by slot and
argument, then all outputs by representative and declaration.
In mode 0 a file supplies its raw digest. In mode 1 it supplies
0 to 135 bytes, with length hidden. Do not infer the truth of a
digest witness or physical access from these openings.

* C_i = H(full canonical command). Plan = H(K9PL, p, H(P),
  C_i for each representative in slot order).
* Form a binary Merkle tree over the source digests. A leaf is
  H(K9SL, index, digest). Fill to the next power of two with
  zero digests, using the actual index. The empty tree has a
  zero root. A parent is H(K9SN, left, right). Source =
  H(K9SR, s, number of real leaves, tree root). P fixes the
  correspondence between indices and locations.
* Apply [the existing key rules](RUN.md). Write F(h) for text
  of the 64 lower case hex digits of h. For a plain action,
  snapshot and key are H(text kiln-action-v1, F(tool), F(C_i),
  F of each read digest). With discovery use text kiln-snapshot-v2,
  F(tool), F(C_i), ordinary count, ordinary F values, candidate
  count, then candidate location, available word 1 and F value
  for each candidate. Hash that to get the snapshot. The key is
  H(text kiln-action-v2, F(snapshot), found count, then location
  and F value for each found read). Preserve argument order and
  duplicates in each group. Use producer outputs by location.
* B_i = H(K9OB, key, output count, ordered output digests).
  An eligible record has a validity byte 1, its snapshot and
  its B. Inactive records are 65 zero bytes. Cache =
  H(K9CA, c, all eight records). Require distinct valid snapshots.
  A hit requires the matching B as well as the snapshot. This
  checks the selected manifest even though lookup starts at
  the snapshot. Require a hit exactly on a match for a deterministic
  tool without force. Otherwise require a miss. In particular, an
  older eligible key still counts.
* D = H(K9OU, d, plan, B_i in representative order). The verifier
  also binds O and the other roots in the transcript.

## Rows

The verifier expands the public plan into the following recipe.
It derives every selector, wire, weight, position and round
constant. No such values arrive as prover advice. Each hash takes
25 rows per padded rate block plus one digest row. The last
block uses 06 at the end of the message and 80 at byte 135
(hex, combine by XOR). Reserve the maximum number of blocks
for the selected-read hash as if all candidates were found.
Fill its unused rows with zeros.

In order use one blinder row, the eight records, one 26-row
region per file, command hashes, plan hash, source tree in
level order, source root hash, cache hash, then for each
representative its snapshot, optional discovery key and B,
then D. Use 28 duplicate comparisons in increasing pairs, eight
comparisons per representative in cache order and two events
per representative. Pad at the end to the least power of two
m from 256 through 2048. Mode 0 uses a digest data row and
25 zero rows per file. Mode 1 uses a one-block hash. Thus
the checked row count depends on the graph alone.

Each main row has 2825 base field elements. A[1600] and V[1088]
are bits. Check b(b-1) for each. There are 136 auxiliary base
values J and one match counter. Use zero for all unused main
cells. Index a lane by x+5y, then the bit by z from the low
end. Pack eight bits low first. There are 136 byte ports. Each
is a linear combination of packed bits, constants or hex digits
selected by the public row kind.

* An absorb row has the prior state in A and the rate block in
  V. Require zero state at the start of each hash. XOR the
  rate into the state and keep the capacity unchanged. Use
  xor(a,b) = a+b-2ab. A file block starts from zero and uses
  A[0..135] instead for a nondecreasing end flag e, ending at
  1. Require e_i (byte_i - 128 [i=135]) = 6(e_i-e_(i-1))
  with e_(-1)=0. This permits a single private padding boundary.
  For command holes require printable ASCII with high bit zero,
  bit 5 or 6 set and (127-byte)J=1. Constrain all framing,
  padding and public bytes exactly.
* On each of 24 rounds A is the post-theta state T. V holds
  the five 64-bit input parities C and five post parities P.
  P is xor(C, xor(C_left, rot1(C_right))). For each x,z
  require t(t-2)(t-4)=0 for t=sum_y T-P. The reconstructed
  input is xor(T, xor(C,P)). The five reconstructed bits
  therefore have parity C. Rotate and permute T as in FIPS 202
  to give L. Compute xor(L_x, (1-L_(x+1))L_(x+2)) in each row,
  then XOR the public iota constant into lane zero. Require all
  1600 outputs to be the next input, or the A of the next
  absorb or digest row. Fuse the round and iota selectors.
* A digest exposes its first 32 A bytes and their 64 lower
  case hex characters on the internal ports. For a nibble n,
  flag = b3 (b2+b1-b2*b1) and character = 48+n+39*flag.
  Give the high nibble first. A data row can supply the same
  digest format. Other data ports read A bytes. A record uses
  snapshot, B and validity internally. Validity is a bit.
  Inactive records have zero data.
* A comparison uses the record pair, query pair and validity
  byte. For duplicates also use the other validity. For
  each of eight 32-bit snapshot differences x, constrain
  x*eq=0, x*J=1-eq, eq*J=0. Multiply the validity and equality
  bits one at a time with constrained prefix bits. Forbid a
  match between two valid records. For a reusable query require
  equal B on a match. Start the count at zero, add each match
  and require the final count to equal the hit bit for an
  eligible query. Forced or volatile queries must say miss.
* Each event has one start or finish. Only representatives
  can occur. Initially all active and done bits are zero.
  Start requires neither bit and requires every direct producer
  done. Finish requires active. Update active by start minus
  finish and done by finish. The final bits must be inactive
  and exactly the representatives done. A unary count at each
  boundary equals the active population and has no bit at or
  above k. A successful finish binds the corresponding supplied
  outcome. This proves a legal logical schedule, not a timing
  measurement. Check the real worker boundaries separately.

## LogUp

For a supplier at row i and port j give it ID 1+136i+j.
Each use has its supplier's ID. Give each use weight 1, and
each supplier the negative of its number of uses. Other ports
have weight and ID zero. The verifier constructs both arrays.
At most 278528 occurrences fit. Even the largest packed token
256 ID + byte is below 2^27. No count can wrap modulo p.

After binding the main trace draw z in the quadratic extension
outside the base field. Use 136 extension inverse columns I
and one extension sum S. Require I_j(z-256 ID_j-byte_j)=1
even at weight zero. Require S_0=0 and S_next-S=sum weight*I
on every row, including wrap to row zero. Test zero denominator
before inversion. The last identity forces a zero total.
As rational functions, distinct tokens have separate poles.
Each nonzero coefficient gives a nonzero numerator after
clearing denominators. At one random z the test is probabilistic.
For fixed committed unequal multisets its false equality has
at most 278527 roots among p^2-p allowed points. No prover
can change multiplicities after seeing the pole.

## Polynomial check

Use the [S8 field](PROOF.md), p = 18446744069414584321,
E = K[u]/(u^2-7). Use canonical 64-bit residues. An E value
is its two base coordinates in constant then u order.
Let N=16m, d=2m, r=log2(d), h=log2(N), q=64. The trace domain
is generated by g=7^((p-1)/m). Test on x_i=7*7^((p-1)i/N).
These cosets are disjoint. The next row is at i+16 modulo N.

Interpolate each main and lookup column on the subgroup. Add
(X^m-1)b with a fresh independent polynomial of degree below m
over the column field. Commit to rows on the test coset. The
verifier derives public columns by Lagrange interpolation with
no mask. In the numerator combine all base and extension checks
with successive powers starting at 1 of a fresh E challenge
alpha, in the order of the common constraint evaluator. Control
flow in that evaluator may use the public graph only. The verifier
checks the same identities at both signed openings. Neither
the witness generator nor a prover result supplies a selector.

Fixed degree is below m. Trace degree is below 2m. A rotated
trace has the same bound. A packed byte or flag is linear before
selection. Use at most one fixed selector times a cubic in trace
columns. For a port of degree below 3m an inverse equation has
degree below 5m. Separate the iota and transition selectors.
The numerator has degree below 7m. Interpolate the quotient
Q = numerator/(X^m-1) on the 8m even positions. Require its
degree below 6m. Write Q in six parts of length m in powers of
X^m. For j=0 through 5 publish masked parts
Q'_j=Q_j+X^m a_j-a_(j-1) with independent E polynomials of
degree below m for indices 0 through 4. Set a_(-1)=a_5=0.
They telescope. Each part has degree below 2m. Commit to
these parts and an independent uniform E polynomial R of
degree below 2m. Verify the numerator equals
(x^m-1) sum x^(jm) Q'_j(x). Even with parts of degree up to
2m-1 the right side has degree below 8m, strictly below N.

After that commitment draw lambda. Form F_0 = R plus the
successive powers of lambda starting at 1 as exponent times
each main column, lookup column and quotient part in order.
All have the same strict bound d. For each fold with coin t
take (F(x)+F(-x))/2 + t(F(x)-F(-x))/(2x). Square the domain
and halve the degree bound. Commit F_1 through F_(r-1).
F_r must be constant. Bind that value before queries. For
each query reconstruct F_0 from the authenticated opening.
Check the selected sign at each next pair and the final
constant. There is no free first layer or last fold.

## Transcript and proof bytes

Frame H(K9F1, tag, tree, N, index, height, payload byte count,
payload). Use tree 0 for the main trace, 1 for LogUp, 2 for
the six parts followed by R, and j+2 for F_j. A leaf has
tag 1, its index, height zero, a fresh private 64-byte salt
then the canonical row. A parent has tag 2, index in its
level, height from the leaves and left then right raw digests.
An opening has the same salt, row and the sibling at each
height starting at zero. Derive left or right from the index.
Keep the main root external. The statement is external too.

The proof starts with KILNSTK1, m, N, 2825, 137, 6, 64.
Initialize the state with tag 3, tree, index and height zero,
payload H(statement), the 32-byte header and main root.
For a commitment use tag 4, its tree, index and height zero,
payload state and root. For a coin use tag 5, tree field
equal to the coin kind, index equal to the round, height
equal to the attempt starting at zero, payload state. Take
the first two canonical residues from the first 16 bytes.
Reject a zero imaginary coordinate. Use at most 16 attempts.
On success the whole digest becomes the state.

1. Draw the pole (kind 1, round 0). Read and bind the lookup
   root. Draw alpha (kind 2, round 0).
2. Read and bind the parts root. Draw lambda (kind 3, round 0).
3. For j=0 to r-1 draw fold coin (kind 4, round j). Except
   on the last fold, read and bind the next fold root.
4. Read a canonical E constant. Seal with tag 6, tree, index
   and height zero, payload state and constant. For each
   query 0 to 63 use tag 7, tree and height zero, query as
   index, payload seal. Take the low h-1 bits for i. Allow
   repeated positions. Use no data-dependent retry on a query.
5. For each query open tree 0 at i, i+N/2 and those same
   positions shifted by 16 modulo N. Then open tree 1 in the
   same order. Open tree 2 at the unshifted pair. Check the
   two quotient identities. For each j from 1 through r-1
   reduce i modulo half the current length and open plus
   then minus. Check the fold from the preceding pair before
   advancing. Verify the constant after the last pair.

Reject bad arguments and lengths, unsupported plan, public
format or outcomes, excessive rows, wrong proof header,
coin exhaustion, invalid residue, invalid authentication,
constraint mismatch, fold or final mismatch. Reject truncation
and suffixes. On the prover side also refuse a bad witness,
denominator, randomness failure, or allocation failure.
Stop at the first error. Return no partial root or proof.
The same statement and external root allow replay in S9.

Use [air.h](../src/air.h) for the C interface. `air_count` uses
the graph. `air_shape` also checks the public options.
`air_commit` is a host helper that forms a statement and a
private receipt. It does not test the visit word or establish
cache consistency. `air_prove` takes the expected statement and
the private witness. On success it returns the root, proof and
work counters. Free `proof.data` once. Keep output arguments
separate. On refusal discard scratch buffers. No completed proof
or root is returned. `air_verify` takes the expected statement,
expected root and exact proof bytes. It never takes the receipt.

| Result | First failing check |
| --- | --- |
| AIR_ARGUMENT | Missing required C argument |
| AIR_LENGTH | Wrong length, truncated field, suffix or insufficient output space |
| AIR_FORMAT | Magic, command tag, redacted payload or root text |
| AIR_PLAN | Invalid bounded command, location, tool digest or graph |
| AIR_SOURCES | Ninth distinct source |
| AIR_LIMIT | Row or message capacity |
| AIR_OUTCOME | Mode, flags, visit decision or discovery mask |
| AIR_FILE | Wrong digest width or overlong private file |
| AIR_WITNESS | Mismatched graph, invalid cache flag or malformed visit word |
| AIR_DENOMINATOR | Undefined inverse |
| AIR_BALANCE | Nonzero final LogUp sum during generation |
| AIR_CONSTRAINT | Failed direct identity check or evaluator bound |
| AIR_MEMORY | Allocation or storage bound |
| AIR_ENTROPY | Missing, short or failed random source, or exhausted mask trials |
| AIR_HEADER | Proof magic or dimensions |
| AIR_COIN | Exhausted public challenge trials |
| AIR_RESIDUE | Noncanonical field coordinate |
| AIR_PATH | Authentication failure at the requested position |
| AIR_QUOTIENT | High coefficient during division or failed quotient identity |
| AIR_FOLD | Fold does not equal the selected next value |
| AIR_FINAL | Last evaluations disagree or a fold misses the final constant |

## Local streams

These raw streams exercise the host interfaces without a session
or durable proof file. Supply a word giving the statement length
and the exact statement first. The public byte cap is 32768.

* `langc prove FILE NAME` checks the entire file and selects a
  prove declaration. After the public input give the four private
  blinders in order, the eight 65-byte records, then for each file
  a length word and its bytes. End with the private ASCII event
  word (four bytes per representative, no terminator). Use the
  selected graph for the private commands. On success stdout is
  the proof. Stderr gives the external initial commitment in 64
  lower case hex digits and LF.
* `langc verify ROOT` takes the public input followed only by the
  proof. ROOT is exactly that external hex commitment. Success
  prints `ok` and LF, with empty stderr and exit 0. The separate
  verifier test executable takes ROOT directly.

Require EOF at the specified boundary. A refused stream returns
exit 1, empty stdout and `langc: CODE` plus LF on stderr.
Use AIR_FORMAT for a malformed root, AIR_LENGTH for a truncated
or extended stream and AIR_PATH for a bad opening. A source
error uses the usual checked response instead. Keep every
checked prefix. The caller must protect private input and must
authenticate the statement and the initial root separately.
Check the public graph against the selected declaration before
reading private data. The proof is complete before the first
write. A failed output write is an IO failure with exit 2.
Discard both streams on any failure.

## Limits and observations

Let L(w,h)=64+w+32h bytes. Each query takes
4L(22600,h)+4L(2192,h)+2L(112,h) plus
2 sum L(16,h-j) for 1 <= j < r. Add 48+32(r+1) once.

| m | N | r | proof bytes |
|---:|---:|---:|---:|
| 256 | 4096 | 9 | 6975856 |
| 512 | 8192 | 10 | 7055760 |
| 1024 | 16384 | 11 | 7139760 |
| 2048 | 32768 | 12 | 7227856 |

The honest prover needs 3113m fresh base coordinates. The main
trace uses 2825m, LogUp uses 274m, the part masks use 10m and R
uses 4m. Use
uniform 64-bit samples with canonical rejection, at most 16
tries each. The (4N-16) leaves need 64 bytes each. The last
committed fold has 16 leaves. The final eight positions are
one constant and have no tree. Reject a short read. The two large
matrices take 22600N and 2192N bytes. The public interpolation
matrix takes 765*8*8m bytes. Check dimensions first.
For L leaves reserve 2L digest slots and L salts. Slot zero is
unused. The fold arrays have 2N-8 extension cells in total.
Keep all working arrays below 1280 MiB together. Use size_t
and check all products before allocation. No input supplies
a free exponent or an unchecked allocation count.

The following counts are in bytes. The private source counts
exclude the four blinders in the caller's witness. The upper
count allows 15 rejected draws before each accepted coordinate.
The last column is the sum of prover allocation requests on the
tested arm64 host. It excludes the caller, stack, IO buffers
and allocator overhead.

| m | Minimum private source | Maximum private source | Prover allocation |
| ---: | ---: | ---: | ---: |
| 256 | 7422976 | 103054336 | 133876072 |
| 512 | 14846976 | 206109696 | 257235336 |
| 1024 | 29694976 | 412220416 | 503878056 |
| 2048 | 59390976 | 824441856 | 997083592 |

For the allocation add sizeof(Prover), proof bytes,
(N+m)(22600+2192), four N-element base arrays, 8m rows
of 765 public coordinates, 8m extension cells for division,
112N bytes for the masked parts, 16(2N-8) for folds and
128(4N-16) for trees. Here sizeof(Prover) is 3623032 and
sizeof(Verifier) is 3802496. The latter with the largest proof,
32768 statement bytes, a four-byte length and the 32-byte root
gives 11063156 bytes. Neither formula measures resident memory.

A full command has at most 3075 bytes before padding. Count 19
for the tag, 68 for the tool path, 4 for determinism, 88 for
the working location, 12 for limits, three counts, eight bindings
of at most 87 bytes, 16 arguments of at most 92 bytes and eight
outputs of at most 88 bytes. The statement takes at most
236+8(32+3075) = 25092 bytes before the length word. A snapshot
with 16 candidates takes at most 20+136+8+16(88+4+68) = 2724.
The discovery key takes at most 18+68+4+16(88+68) = 2586.
The 4096-byte buffer holds 30 whole rate blocks. Stop before
the first excess. These bounds also cover repeated arguments.

Trace generation is linear in m times the fixed width.
The prover uses O(width N log N) field work, O(width N)
hash input and O(width N) memory. Verification uses q pairs,
their rotations, O(q r log N) path hashes and at most
O(q m width) work to derive the public values. Work here
counts rows, rate cells, round calls, trace inversions, constraint
evaluations, transforms, leaves, folds and openings. Each comparison
inverts eight times. On an equal limb invert one and select zero
for the witness cell. Scan all 136 file cells even for an empty
file. The comparison excludes the host run, actual time,
random rejection draws and variable input decoding. There
is no constant-time claim. Test the first excess of each
limit separately. Record measurements apart from bounds.

## Hiding argument and limits

In the ideal honest-coin query experiment, main and lookup
columns have at most 4q distinct evaluations per column.
They are outside the trace subgroup. As 4q <= m, interpolation
of the masks gives independent uniform answers at those
points, including the rotations. Use the same answer for a
repeated point. This works conditionally on the main trace
when masking the lookup trace. The numerator is now fixed at
the 2q unshifted points. At each, enforce its one linear
equation on the six parts. The five fresh masks give the
whole five-dimensional kernel, independently at all distinct
points, since 2q <= m. The combined F_0 is a uniform polynomial
of degree below d given the other columns and the ideal coins.
Sample it first. Derive the R openings by subtraction. Derive
all later openings and the final constant from this same F_0.
This accounts for their correlations. It gives no simulator
for the real roots or an adversarial Fiat-Shamir transcript.
See the [remaining hypotheses](AIR-SOURCES.md).
