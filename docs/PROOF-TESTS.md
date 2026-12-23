# S8 test guide

Run `make proof-test TCC=tcc` to build and run the three C tests.
They are part of `make check`. Use the [protocol](PROOF.md) and
[reference record](PROOF-SOURCES.md) to interpret the checks.
A passing test here is an observation of this implementation.
For the separate tests of Kiln steps, use the
[S9 test guide](AIR-TESTS.md). The S8 vectors and refusal counts
apply only to this component.

## How to call the component

Include [proof.h](../src/proof.h). Supply a ZkClaim with m rows,
32 public context bytes and a canonical ZkFp value. A ZkWitness
points at exactly m private coefficients. Give the prover separate
storage for the root and the proof. On ZK_OK transport only the
first length.n bytes. Keep the original commitment for verification.
A ZkView supplies the bytes and the exact available length.
Use disjoint objects, valid C pointers and readable spans. The
API checks null arguments. C cannot detect a forged non-null
pointer. Verification uses the public claim, root and view alone.

```c
ZkStatus result = zk_prove(&claim, witness, &root, &proof);
if (result == ZK_OK) {
    ZkView bytes = {proof.bytes, proof.length};
    result = zk_verify(&claim, &root, bytes);
}
```

The production function reads the operating system random device
on each call. It uses no deterministic seed. The test that supplies
a tape compiles a separate translation unit. Keep the proof and
the witness in caller storage outside the 65536-byte stack charge.
Use the verifier files field.c, commit.c, verify.c and sha3.c.
Add fri.c to link the prover. No SQLite or command handler is
needed for the C component.

## Fixed answers

The [five NIST rows](../test/s8/nist.kat) give the number of
bytes, message and raw digest. Use the 0, 8, 16, 1080 and 1088
bit cases of SHA3_256ShortMsg.rsp. The 00 for the empty message
represents zero input bytes. The [other answers](../test/s8/rounds.kat)
come from a separate C99 program. It used no Kiln object or header.
It used the one-shot tiny_sha3 implementation pinned in the
[source record](PROOF-SOURCES.md). The generator checked the
digest of abc, field products and two roots before use.

1. For the first ten rows take a from the following list in
   order. For b move forward five entries with wraparound.
   Use 0, 1, 2, 7, 2^32-1, 2^32, 2^63, p-2, p-1 and
   0x0123456789abcdef. Put x = a + bu and y = b + 7u.
   Each row gives a+b, a-b, ab, the inverse of a, xy and
   the inverse of x, encoded as in the protocol. For zero the
   inverse slot stays zero and inversion must fail. The reference
   uses bitwise multiplication by repeated doubling and addition.
2. The next four rows are SHA3-256 of bytes (13i+17) mod 256
   for i from zero to one below the length. The lengths are
   137, 271, 272 and 273. Check every split of all nine inputs
   against the existing stream and compare the raw proof adapter.
3. For each power of two from 8 to 1024 use public context
   00, 01, ..., 1f. The constant coefficient is p-1. The other
   coefficients are their indices. Use v = m(m-1)/2 - 1.
   For block t and offset k, both from zero, use
   `(29t + 17k + 5 + floor(t/256) [k=63]) mod 256`.
   This public tape is for tests only. Draw in protocol order.
4. The reference derives Q by synthetic division. It combines
   polynomial coefficients and folds adjacent even and odd
   coefficients directly. It evaluates by Horner's rule and a
   recursive even and odd split. It builds the tree recursively.
   The prover uses iterative transforms, division at evaluation
   points, a bottom-up tree and folds on evaluations.
5. A case gives the initial transcript. Each round gives the
   first pair, first leaf digest, first parent, root, state
   after binding the root, lambda in round zero and the round
   challenge. Then come the final constant, seal, ordered query
   indices and SHA3-256 of the whole proof. Decode all hex
   before comparison. The 408 answers cover 60 rounds. Do not
   count the eight size labels as vectors.

The small proofs are raw bytes written as lower case hex, 32
bytes per line except the last. These are the SHA-256 file pins
including LF. They identify the fixtures only.

```text
bf7d15c24f94202ef0358aff2b12e25a22740f547bf0de33b94b315076e200a8  nist.kat
7dc046554614a7673ecda0e86d9f1fb9ec7c27fdeb7bf2b9aee55063225de8e1  rounds.kat
324e23a9737ab3cdd9425c0d9dd742c29263c8d9f9264889c33c904f318dfcac  valid.hex
d3f8d67e3b5b09b5c84cf4fc28569a6983897baf87cac6f65335ad95b46ac369  fold.hex
7a71ccce432898ac6ec348ff441f7846d057ef7e1d07ae0ba451b010a99efac7  final.hex
```

## Exact decisions

Each call returns one status. No call prints any bytes to either
stream. The C tests check both streams. A matching suite exits
0. A failed test assertion exits 1 and reports its source and
line. The C calls themselves do not exit. See the [first error
order](PROOF.md#first-error-and-test-contract). No S8 case is a
Kiln item. The old checked fixture gate retains its JSON,
diagnostics, positions, hints, prefix counts and process exits.

The [standalone test](../test/verify.c) uses m = 8 with the
public fields above. The expected first root is
`b68eda01f7a427f6c1e0887a5352f31e35c24609affb3e7302223cad9ba72e9e`.
The [valid input](../test/s8/valid.hex) gives ZK_OK twice.
For [fold.hex](../test/s8/fold.hex) add one to the real part
of the first folded polynomial's constant before committing it.
Rebuild the subsequent messages and all paths. Expect ZK_FOLD.
For [final.hex](../test/s8/final.hex) add one to the imaginary
part of the final constant. Recompute the seal, queries and paths.
Expect ZK_FINAL. These decisions require valid paths.

For a single low bit flip use the following zero-based byte offsets.
Ranges include both ends. Each case starts from the valid input.

| Offsets | Status |
| --- | --- |
| 0 to 7 | ZK_FORMAT |
| 8 to 27 | ZK_SIZE |
| 28 to 67 | ZK_PUBLIC |
| 68 to 99 | ZK_COMMITMENT |
| 100 to 243 | ZK_TRANSCRIPT |
| First eight bytes of each record from 244 on | ZK_ORDER |
| Remaining bytes of each record | ZK_OPENING |

A query has four records of 312, 264, 232 and 200 bytes.
The test checks every shorter prefix, every byte flip, illegal
residues p and 2^64-1, swapped fields, paths and records,
argument and dimension errors, replay under changed claims and
the order of simultaneous errors. See public_inputs and wire for
the exact spans, substitutions and expected status on each call.
There are 8829 refusals including 4276 prefixes and 4276 flips.

[Field checks](../test/field.c) count 21 vectors, 1000 triples,
14 encoding checks, 65152 points and 1236 split positions. Keep
the 65636 comparisons with bit multiplication separate. Each
triple checks commutativity, subtraction, associativity of
multiplication and distributivity. Check a maximum degree
monomial and X at every point of each initial transform.

[The tape test](../test/proof.c) compares each proof with its
reference before verification. It checks 13 repeated positions
and both signs. See invalid_input, failures and edges for every
input and status, including allocation failure, a missing source,
a short last block, excess tape, read and close failure, rejection
of a full block and challenge exhaustion. The test source reports
extra tape at close. A production random stream has no fixed end.
The test checks a zero challenge on the eighth attempt and counts
all attempts. It checks that private work is clear at release.
It checks 11 successful cases and 25 refusals, then counts eight
additional maximum-size refusals and a replay separately.

[The fresh test](../test/fresh.c) has no substitutions. At each
endpoint use the fixed witness twice, the zero witness and one
with only its last coefficient p-1. Check all eight proofs again.
At both sizes swap the expected root and require ZK_COMMITMENT.
A difference under new randomness cannot prove hiding. Report
the maximum times separately from gate time and process memory.
