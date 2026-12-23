# Sources for the S9 experiment

Review date 2026-12-22. Use the dates on the texts. A date in an
archive URL may be later. See also [S8 sources](PROOF-SOURCES.md)
for the field, FRI, corrections to proximity results and hash tests.

## Arithmetic and hashing

* Ben-Sasson, Bentov, Horesh and Riabzev,
  [Scalable, transparent, and post-quantum secure computational
  integrity](https://starkware.co/wp-content/uploads/2022/05/STARK-paper.pdf),
  2018-03-06, sections 2.2, 2.3 and appendix B. Use an algebraic
  intermediate representation (AIR). State the boundary equations,
  local step and public trace length. The polynomial equations need
  an actual transition to the correct neighbour.
* Ben-Sasson et al.,
  [ethSTARK Documentation, version 1.2](https://opencryptology.org/2021/582/versions/20260428T172000Z.pdf),
  July 2023, sections 3.3 and 5.1 to 5.3. A numerator that vanishes
  on a simple domain is divisible by its vanishing polynomial.
  Account for the degree of selectors and rotations. Equalize the
  tested degree bounds before batching. S9 has no DEEP evaluation.
  Its sampling rule has to stand on its own.
* NIST, [FIPS 202](https://doi.org/10.6028/NIST.FIPS.202), August
  2015, sections 3 to 6.1. Use Keccak-f[1600], 24 rounds, rate
  1088, capacity 512 and the SHA3 domain bits. The
  [errata and 2025-03-13 revision notice](https://csrc.nist.gov/pubs/fips/202/final)
  correct the loop bound in appendix B, algorithm 10 to 2m. There
  is no change to the round function or SHA3-256 in that correction.
  The input 61 62 63 has suffix 06 and final byte 80 in one rate
  block. At 135 input bytes the two padding bytes combine to 86
  in hex. At 136 bytes a new block is needed.

## Lookups and composition

* Habock, [Multivariate lookups based on logarithmic
  derivatives](https://opencryptology.org/2022/1530/versions/20260915T052847Z.pdf),
  text dated 2023-03-31, updated archive 2026-09-15. Read the
  revision note, lemmas 2 to 5 and section 3.1, protocol 2. The
  update clarifies the cost in degree and commitments. Commit
  before drawing the pole. Bound multiplicities below the
  characteristic. Repeated reads count each time. Use distinct
  labels and rule out poles. S9 uses a univariate running sum.
  It does not use a multivariate sumcheck or import its error bound.
  For example, a cell numbered 1 with value 5 has token 261.
  Two reads of it cancel a supply of weight -2 at every allowed
  pole. Replacing one read by value 6 leaves
  1/(z-262) - 1/(z-261), which cannot be zero. Giving both reads
  weight zero would lose the check. The verifier fixes all weights.
* Habock and Al Kindi, [A note on adding zero-knowledge to
  STARK](https://opencryptology.org/2024/1037/versions/20260428T172000Z.pdf),
  2025-02-20, sections 2 to 4, in particular lemma 3. Count
  evaluations that constraints and shifted rows expose. Splitting
  a quotient can give more equations. S9 adds fresh randomness in
  the kernel of recombination. For two parts and t = x^m, the
  changes (t*a, -a) leave the sum with weights (1,t) unchanged.
  The first part alone now depends on a. This check requires t to
  be nonzero and enough independent samples of a.
* See [the FRI review](PROOF-SOURCES.md) for the 2024-12-17
  [FRI summary](https://eprint.iacr.org/2022/1216) and
  [Aurora](https://eprint.iacr.org/2018/828), 2019-05-08, theorem
  8.5 and protocol 8.6. Commit a full independent random word
  before batching. Preserve a strict common degree bound through
  every fold. A length check alone cannot test a final fold.

## Reference implementations

The checked upstream Plonky3 revision was
[0d803737](https://github.com/Plonky3/Plonky3/tree/0d803737b681774186cd283b1fd2d8e493655c82),
dated 2026-10-26. These are comparisons of design choices.
No source from that project is linked.

* [Keccak AIR](https://github.com/Plonky3/Plonky3/blob/0d803737b681774186cd283b1fd2d8e493655c82/keccak-air/src/air.rs)
  and columns.rs use bit checks, the two parities and the rotated
  permutation. For five bits of sum 3 the post parity must be 1.
  Then the difference is 2. The other choice gives 3, outside
  the allowed set 0, 2, 4. A parity equation alone cannot restrict
  arbitrary field elements to bits.
* [Lookup](https://github.com/Plonky3/Plonky3/blob/0d803737b681774186cd283b1fd2d8e493655c82/lookup/src/logup.rs),
  count.rs and challenges.rs separate count limits, challenge
  powers, interactions and the balance check. S9 packs two small
  values injectively. It needs no random tuple compression.
* [AIR](https://github.com/Plonky3/Plonky3/blob/0d803737b681774186cd283b1fd2d8e493655c82/air/src/air.rs),
  [symbolic degree](https://github.com/Plonky3/Plonky3/blob/0d803737b681774186cd283b1fd2d8e493655c82/uni-stark/src/symbolic.rs),
  prover.rs, verifier.rs, transcript.rs and the batch verifier
  check shape, next-row use, quotient dimensions and domain sizes.
  Keep the access check from this revision in mind. S9 always
  authenticates the complete next trace row in the same tree.
* The [transcript draft](https://datatracker.ietf.org/doc/draft-irtf-cfrg-fiat-shamir/04/),
  revision 04, 2026-11-02, sections 3, 5, 6 and 8 motivates a
  fixed order, canonical encodings and distinct domains. S9 uses
  its own byte format. See the S8 source notes on libiop and
  the separate randomness for each Merkle leaf.

## Checks in the ideal experiment

Use fresh independent draws here. Put A = p(p-1). Each public
trial accepts exactly A of 2^128 pairs. The accepted pair is
uniform on E outside K. The other 16 bytes of the digest also
enter the next state. The rejection probability is less than
2^-31. For at most 3+r <= 15 coins the chance of exhausting a
16-trial limit is below 15 times 2^-496. A private base trial
rejects with probability (2^32-1)/2^64. The corresponding bound
is 6375424 times 2^-512 for the masks. IO failure is separate.
Each query uses a different index. Its low h-1 bits are uniform
on the N/2 pairs. Repeated positions are allowed.

The following checks require fixed inputs before their draw.
They do not give a bound for the complete proof.

| Draw | Premise and conditional check |
| --- | --- |
| z | An unequal multiset of packed tokens has at most 278527 exceptional poles among A choices after clearing the denominators. Every token is in K. |
| alpha | At a fixed offending row the nonzero vector of 6217 residuals gives a nonzero polynomial of degree at most 6216. Its zero probability is at most 6216/A. |
| lambda | If a committed word is outside the exact degree subspace, take a linear functional that vanishes on the subspace and is nonzero on that word. Apply it to the batch. The coefficient of that word's power is nonzero. The probability of exact membership is at most 2968/A. This says nothing about distance to the subspace. |
| Query pair | Assume all committed columns are evaluations of polynomials of the required degrees. A nonzero quotient residual has degree below 8m. Fewer than half the N/2 pairs can have two zeros. Under these premises the probability that all 64 pairs pass is below 2^-64. |

Account for the whole hashed input to each K9F1 frame. Each
has a 28-byte prefix. Payload sizes for tags 1 through 7 are
64 plus the row size, 64, 96, 64, 32, 48 and 32 bytes. Row
sizes in tree order are 22600, 2192, 112 and 16 at each fold.
The header is 32 bytes. The statement is hashed separately.
The verifier derives the tree, index, height, sample attempt
and stage. See [the byte rules](AIR.md) for the separate
content, plan, cache, source and output domains.

## Transfer still needed

[BCS](https://eprint.iacr.org/2016/116.pdf), 2016-02-10,
sections 3.2 and 7, theorem 7.1 and lemma 7.5 use state
restoration for classical soundness. The hiding argument needs
statistical honest-verifier zero knowledge and privacy of the
truncated, salted tree in a programmable oracle.
[Chiesa, Manohar and Spooner](https://eprint.iacr.org/2019/834.pdf),
2020-01-14, sections 8.1 to 8.6, theorem 8.6 treats their
specific BCS transform in the quantum random oracle model.

Use the relation in [AIR.md](AIR.md). The ideal coins are a
pole, constraint and batching coefficients, each fold challenge
and a final list of positions. An argument for the theorem must
define a predicate on every prefix. On a false statement it must
start at zero. A prover message cannot change zero to one. A
terminal zero must reject. From every zero prefix each verifier
message can enter one with probability at most the proposed
round error. This includes the lookup round, all low-degree and
batching steps and the final opening game. A test on the last
query gives no such predicate. Section 8.6 asks for more on the
original chain, including prefixes with missing verifier messages
and the effect of filling one with fresh coins. There is no proof
of either condition for S9. No knowledge claim is made. That
claim would also need the partial-transcript extractor of
definition 8.5. The bound of order t^2 e + t^3 / 2^lambda
includes the cost of oracle queries to check openings.

An ideal simulator for some answers does not simulate a supplied
initial root, authentication paths and the exact hash chain.
The different domains, rejection and abort rules, external input
and message lengths need a reduction. Treating SHA3 as a quantum
random oracle is an assumption. S8's example at delta = 3/8
already has 2N/p^2 above 2^-113 at its cap, despite (5/8)^192
below 2^-130. S9 has its own dimensions. No 128-bit or
post-quantum guarantee follows. These remain goals. No lattice,
pairing or discrete-log assumption enters this design.
