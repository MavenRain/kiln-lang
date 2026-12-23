# S8 sources and proof boundary

These are design inputs for the C components. Read
[the protocol](PROOF.md) for the local choices. The publications
do not certify this implementation. The review date is 2026-12-22.
See the [S9 source review](AIR-SOURCES.md) for the AIR, LogUp,
degree bounds, split quotient and protocol composition.

## Arithmetic and hashing

* Polygon Zero Team, [Plonky2, Fast Recursive Arguments with PLONK
  and FRI](https://github.com/0xPolygonZero/plonky2/blob/5d9da5a65bbcba2c66eb29c035090eb2e9ccb05f/plonky2/plonky2.pdf),
  draft of 2022-09-07, sections 2 and 2.1. Use the 64-bit prime
  2^64 - 2^32 + 1 and X^2 - 7. Compare the modulus, generator and
  table in [Plonky3, goldilocks.rs](https://github.com/Plonky3/Plonky3/blob/0d803737b681774186cd283b1fd2d8e493655c82/goldilocks/src/goldilocks.rs)
  and the binomial in [extension.rs](https://github.com/Plonky3/Plonky3/blob/0d803737b681774186cd283b1fd2d8e493655c82/goldilocks/src/extension.rs)
  at 0d803737, dated 2026-10-26. Use canonical residues at the
  boundary, even if a library accepts more than one representative.
* NIST, [FIPS 202, SHA-3 Standard](https://doi.org/10.6028/NIST.FIPS.202),
  August 2015, sections 3 through 6.1 and Appendix B. SHA3-256 has
  a 136-byte rate, a 512-bit capacity and the SHA-3 suffix. Follow
  the [correction to Algorithm 10](https://csrc.nist.gov/pubs/fips/202/final)
  in the non-normative bit conversion (the upper bound is 2m).
  The 2025-03-13 planning note announces a revision. Keep the
  2015 definition. The [CAVP byte vectors](https://csrc.nist.gov/projects/cryptographic-algorithm-validation-program/secure-hashing)
  are CAVS 19.0, SHA3_256ShortMsg.rsp, 2016-01-28. They give
  independent tests, with no claim of CAVP validation.
* Markku-Juhani Saarinen, [tiny_sha3](https://github.com/mjosaarinen/tiny_sha3/tree/dcbb3192047c2a721f5f851db591871d428036a9),
  revision dcbb3192, dated 2016-09-21. Use the one-shot SHA3
  function with 32 output bytes as an independent test reference.
  Keep that code outside the build.
* Laurie et al., [RFC 9162, Certificate Transparency Version 2.0](https://www.rfc-editor.org/rfc/rfc9162.html#section-2.1),
  December 2021, sections 2.1.1 and 2.1.3. Use distinct leaf and
  parent inputs, ordered children and index-directed inclusion
  paths. This protocol uses complete trees, salts, position tags
  and SHA3. It does not encode a certificate log.
* [Fiat-Shamir Transformation](https://datatracker.ietf.org/doc/draft-irtf-cfrg-fiat-shamir/04/),
  IRTF draft 04, 2026-11-02, sections 3, 5, 6 and 8. Bind the
  suite, session context, instance and fixed message order.
  Reject alternate encodings. This is guidance from a draft.
  S8 uses a framed SHA3 chain, with no claim of wire compatibility
  with its duplex sponge.

## Low degree and masking

* Ben-Sasson, Bentov, Horesh and Riabzev,
  [Fast Reed-Solomon Interactive Oracle Proofs of Proximity](https://doi.org/10.4230/LIPIcs.ICALP.2018.14),
  ICALP 2018, article 14, section 2. Separate the commit and query
  phases. Here the two members of a fiber are x and -x. Their
  image is x^2. Each fold halves the degree bound.
* Ben-Sasson, Carmon, Ishai, Kopparty and Saraf,
  [Proximity Gaps for Reed-Solomon Codes](https://eccc.weizmann.ac.il/eccc-reports/2020/TR20-083/),
  TR20-083 revision 3, 2021-07-03. See the unique decoding result
  and Appendix D. The authors corrected the proof of the
  Polishchuk-Spielman lemma there. Use the revised statements.
* Block, Garreta, Katz, Thaler, Tiwari and Zajac,
  [Fiat-Shamir Security of FRI and Related SNARKs](https://eprint.iacr.org/2023/1071),
  paper dated 2024-02-15, [checked text](https://opencryptology.org/2023/1071/versions/20260428T172000Z.pdf).
  Use Algorithm 1 and section 5, in particular Corollaries 5.5 and
  5.9 and Lemma 5.10. A single challenge in powers has a batching
  cost. Do not apply the bound for independent weights unchanged.
  See also Habock, [A summary on the FRI low degree test](https://eprint.iacr.org/2022/1216),
  paper dated 2024-12-17, on batching and degree correction.
  S8 tests the same strict degree bound on all three words.
* Ben-Sasson et al., [Aurora, Transparent Succinct Arguments for
  R1CS](https://eprint.iacr.org/2018/828), 2019-05-08, Theorem 8.5
  and Protocol 8.6. Add a separate random codeword to the word
  tested for proximity. Commit it before taking the challenge.
* Habock and Kindi, [A note on adding zero-knowledge to STARK](https://eprint.iacr.org/2024/1037),
  [revision dated 2025-02-20](https://opencryptology.org/2024/1037/versions/20260428T172000Z.pdf),
  section 2, Protocols 1 and 2 and Lemmas 1 and 2. Count the
  distinct base evaluations and the extension coordinates that
  a query can expose. Account for the full folding cascade. The
  second mask is essential. Sections 3 and 4 discuss extra constraints
  and quotient decompositions. Their conclusions do not give S9
  a masking proof for free.
* In Plonky3 at the revision above see
  [prover](https://github.com/Plonky3/Plonky3/blob/0d803737b681774186cd283b1fd2d8e493655c82/fri/src/prover.rs),
  [verifier](https://github.com/Plonky3/Plonky3/blob/0d803737b681774186cd283b1fd2d8e493655c82/fri/src/verifier.rs)
  and [hiding PCS](https://github.com/Plonky3/Plonky3/blob/0d803737b681774186cd283b1fd2d8e493655c82/fri/src/hiding_pcs.rs).
  Check the sibling values, shape checks, query budget, entropy
  and single use of private data. S8 uses one full extension
  polynomial for the batch mask. It has two independent base
  coordinates. There is no reuse of an opening state.

## What the transform needs

Ben-Sasson, Chiesa and Spooner, [Interactive Oracle Proofs](https://eprint.iacr.org/2016/116),
paper dated 2016-02-10, [2019 archive](https://opencryptology.org/2016/116/versions/20190225T172456Z.pdf),
sections 3.2 and 7, Definition 3.3, Lemma 3.4, Theorem 7.1 and
Lemma 7.5. The BCS transform commits to each prover oracle. Replay
the public coins from the transcript. Authenticate each answer.
The classical result uses state restoration for soundness. For
hiding it uses statistical honest-verifier zero knowledge and
privacy of the truncated Merkle tree in a programmable random
oracle. In particular, a sibling must not give a raw unopened
value. Use 2*lambda fresh random bits per leaf. Here lambda
denotes the 256-bit hash output length in the transform. It
is separate from the batching challenge in the protocol. See also
[libiop, revision a2ed2ec2](https://github.com/scipr-lab/libiop/tree/a2ed2ec2f3e85f29b6035951553b02cb737c817a/libiop/bcs),
2021-05-13, merkle_tree.tcc, bcs_prover.tcc and bcs_verifier.tcc.
They show separate leaf randomness and replay of verifier messages.

Chiesa, Manohar and Spooner, [Succinct Arguments in the Quantum
Random Oracle Model](https://eprint.iacr.org/2019/834), paper
dated 2020-01-14, [2020 archive](https://opencryptology.org/2019/834/versions/20200417T103614Z.pdf),
sections 8.1 to 8.6. Theorem 8.6 concerns their BCS construction
on a public-coin IOP for a relation. Its challenge and root chain
is specified in section 8.2. Check exact message sizes, paths
and query positions. For soundness, Definitions 8.3 and 8.4 need
a state predicate. On a false instance it starts at zero. No
prover step can change zero to one. Every full transcript with
state zero must fail. At each verifier turn, from every zero
prefix the probability of a transition to one is at most e.
A bound just on the last query is insufficient.

For IOP length L and q oracle queries, allow O(q log L) extra
hash queries in t. The soundness bound has order
`t^2 e + t^3 / 2^lambda` in the quantum random oracle model
(QROM). For knowledge the separate Definition 8.5 needs an
efficient extractor from every relevant partial transcript
where the next move crosses the knowledge threshold with more
than the allowed probability. The statistical zero knowledge
part requires an honest-verifier zero knowledge IOP. Section 8.6
needs stronger round-by-round control for the original BCS chain,
including partial transcripts with missing verifier messages and
filling one such message with fresh uniform coins.

S8 has no reduction from its tagged variable-length SHA3 inputs,
salted pairs, external initial root, bounded rejection sampling,
constant message and indexed query hashes to the exact oracle
game of section 8.2. It has no proof of that stronger variant,
no extractor for this interface and no QROM simulation of its
commitments. Real SHA3 is a fixed function. Treating it as a
quantum random oracle is an assumption. The separate oracle
argument in [the protocol](PROOF.md) ends before this transform.
Do not claim 128 classical bits or post-quantum security from
any of these tests. No lattice, pairing or discrete-log assumption
is used. Keep WHIR and STIR for a later measured decision.
