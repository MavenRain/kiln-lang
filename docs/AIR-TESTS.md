# Testing bounded proofs of Kiln steps

Use the [protocol](AIR.md) and its [source review](AIR-SOURCES.md).
The [S8 tests](PROOF-TESTS.md) remain separate. Use TinyCC, C99,
`-Wall -Werror` and SQLite 3. Give `S6_WORK` an existing private
directory. Keep the temporary trees private. The tests never send
statements or proofs to a service.

```text
make fixture-test store-test TCC=tcc
make air-test air-rows TCC=tcc
make air-proof TCC=tcc
make air-streams air-live TCC=tcc S6_WORK=DIR
make -B check TCC=tcc S6_WORK=DIR
```

The final command runs S0 through S10. Require exit 0 and the
markers through `s10 gate: ok`. Use `s9-check` to stop after S9. The
two earlier file sweeps each start thousands of children. Use
`s8-check` for the earlier gates.
The process and compiler tests need the host facilities described
in [RUN.md](RUN.md) and [WORKERS.md](WORKERS.md).

## Checked inputs

Use `build/langc check --json test/s9/NAME.kiln`. Each
[source](../test/s9) has an exact sibling `.expected` file.
Require precisely that one line including LF on stdout. On a
pass require empty stderr and exit 0. On a checked refusal require
exit 1. Use the only diagnostic to form stderr, exactly
`langc: CODE: LINE:COL: MESSAGE; HINT` and LF. Do not skip the
format or second print of a type refusal.

| Name | Parsed | Typed | Laws | Tests | Rows | First decision |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| Empty | 2 | 2 | 1 | 0 | 256 | Pass |
| Alias | 5 | 5 | 1 | 0 | 1024 | Pass, two circuits with one representative each |
| Diamond | 7 | 7 | 1 | 1 | 2048 | Pass |
| Boundary | 15 | 13 | 1 | 1 | 2048 | AIR_LIMIT at 14:1 |
| Early | 3 | 2 | 0 | 0 | 2048 | SCHEDULE at 3:22 |
| Late | 3 | 1 | 0 | 0 | 256 | PATH_BOUNDARY at 2:25 |
| Limit | 11 | 10 | 0 | 0 | 0 | AIR_LIMIT at 11:1 |
| Prefix | 5 | 3 | 1 | 1 | 256 | AIR_TYPE at 4:13 |
| Sources | 5 | 4 | 0 | 0 | 0 | AIR_SOURCES at 5:1 |
| lost/Empty | 1 | 0 | 0 | 0 | 0 | AIR_TYPE at 1:19 |

In Boundary, start with 291 rows for the blinder, entries, plan,
root, cache, D and distinctness checks. Add 40 comparisons and
events, 15 file regions and 15 tree hashes of 26 rows each.
The remaining 12 hashes have 37 rate blocks. This gives
291+40+30*26+12+37*25 = 2048. For the second circuit one more
file needs 26 rows and one command saves 25. Refuse at 2049.
Keep the preceding law, test and first circuit.

See [the syntax change](SYNTAX.md) for both earlier parse
refusals. The [store test](../test/store.c) uses six commands,
including the failed update, comparison of all eight tables,
export, add in a new database and replay. A result of kind
`prove` records the checked layout only.

## Independent answers

The fixed statements use an independent C99 field encoder and
one-shot tiny_sha3. Keep the generator and its copies outside the
source tree. See [the C fixture](../test/air_case.h). For these
answers give the four commitment blinders bytes 0 through 127
in order. Use byte mode. For the empty graph use zero capacity
and k = 1. For the other cases use k = 2. Use the checked
[model](../test/s5/Model.kiln) and its actual literal digest.
For one or two actions use the corresponding first one or two
rules as the graph with capacity equal to the count.

Use A and B#old as source bytes with no line endings. Give a, b,
c and d output bytes A, AB, A and ABA. In the one-action case
there is only the seed and the first output. The cutoff vector
uses the four cold cache entries in slot order and changes B#old
to B#new. Only b runs. For the tool vector use the four latest
entries and the digest of the three bytes cc2 for all tools. The
live tests separately keep both old and new entries for b.

| Statement | Used rows | Bytes before proof | SHA3-256 of statement alone |
| --- | ---: | ---: | --- |
| Empty | 241 | 236 | d1b44601109215e20a319f8e13b8171206c888fa92461f988be63a1984b58f35 |
| One | 457 | 413 | a3414aea667273db4adae8970a78603b9dd09d141b6b82a2564dd61b6b638a98 |
| Two | 724 | 612 | 53305354be609a918fde78fc6ef2b5820debc696c9fe74fcaaea6c8a7d743186 |
| Diamond | 1127 | 979 | e4aad992273c4b85838cc0179e9d112cd077de92411f40bdf70ee1e3fe0dcec1 |
| Cutoff | 1127 | 979 | a956839f3b03f71aee2c0526c65110f8f546af60f691afc0982bd18184396eff |
| Tool | 1127 | 979 | 372457e0855aebea691d0d209bebccbbaf6948c12d280732c7d553401cb60662 |

The [statement test](../test/air.c) requires AIR_LENGTH on every
proper prefix of Empty, Diamond, Cutoff and Tool. Check suffixes,
magic bytes, lengths, all decision and found fields, redactions,
tool spelling, graph limits and the first excess for each vector.
Preserve the first discovery bit when a candidate occurs twice.
The [layout test](../test/air_limits.c) checks two uses against
weight -2, a circular use, 2048 and 2049 rows, 4096 and 4097
message bytes, and the last possible padded block. Only this
test substitutes a trial decoder. Reject invalid residues or a
zero second coordinate. Accept trial 16 after 15 refusals. Leave
both state and result alone after 16 refusals.

## Rows, constraints and lookup

The [row test](../test/air_rows.c) checks the command, final key
and output commitment against independent answers before checking
the equations. In the wide case fill eight bindings of 63 bytes,
eight reads and eight writes. The command has 1036 bytes and hash
`ded78b6fc8c2da93991839e950336e376b8932c0e10346211ceadc0e7e6dbe52`.
The graph fits in 1485 used rows. A ninth source gives AIR_SOURCES.
Exercise empty and 135-byte files. Reject 136 bytes. Use exact
32-byte digests in the other mode. Check both discovery choices.

Use the extension pole (3,1) in the direct checks. Setting the
pole to (256,0) must report AIR_DENOMINATOR at row zero. Changing
the first supply weight must give AIR_BALANCE. Check the first
failing row of bad bits, initial sum, theta input, padding, cache
queries and schedule. Test a selector fault in the evaluator.
The verifier receives no selector bytes. Test a false miss, bad
binding, duplicate or inactive entry, eight hits, forced repeat,
volatile tools, alias, first and last visits and the eighth
occupied slot at k = 7 and 8. Count prefixes from zero in the C
tests. Kiln diagnostics use one-based source positions.

## Proofs with valid and invalid equations

Link [the public checker](../test/air_verify.c) without either
prover, the host key builder or the trace builder. For the empty
statement use four synthetic roots made of bytes 0 through 127.
Use root zero first. Cycle the other commitments by tree index
modulo four. For the final extension value use (7,11). The first
six query positions are 447, 523, 1783, 289, 262 and 1741. The
test also pins the first leaf, state, coins and seal. An all-zero
proof of the right length fails the header. With the correct
header, refuse a noncanonical constant before a bad path.

Only the [tape link](../test/air_prove.c) includes the prover
source to select its private source and construct false messages.
Test missing input, seven bytes, 16 rejections, the last byte
missing and an exact tape. Accept the same proof twice. Change
each header byte, each later root, the final sibling and the
external root. Test nine other consistent input encodings. At
both intermediate sizes put p in the first coordinate of each
opening in query zero. Check AIR_RESIDUE before path comparison.

For the following faults use the cold diamond. Change the low bit
of byte zero for a digest substitution. Retain the genuine producer
digest, change the read byte at the last output binding and compute
the corresponding B and D. Keep the public routing unchanged.
For the hit set the decision of slot zero to hit with no entry.
For B4 commit the invalid word `+0+1-0-1+2-2+3-3`. A different
word has a different main commitment. The public graph by itself
still admits a valid order.

| Case | First bad row | Identity (from 1) | Direct lookup | Verifier |
| --- | ---: | ---: | --- | --- |
| Wrong key | 2047 | 6217 | AIR_BALANCE | AIR_QUOTIENT |
| False hit | 1094 | 6004 | OK | AIR_QUOTIENT |
| Early start | 1120 | 6020 | OK | AIR_QUOTIENT |
| Wrong output digest | 2047 | 6217 | AIR_BALANCE | AIR_QUOTIENT |

For these tests only, drop the excess quotient coefficients after
checking for the division error. Commit the low six parts and
construct all folds, seals and paths. The public verifier must
reach the quotient check. Two further proofs start with a valid
empty traversal. Build the folds after moving one column by a
constant, then open the original column. Expect AIR_FOLD. Separately
change the final constant and recompute the seal and paths. Expect
AIR_FINAL. Keep each native refusal. The production prover exits on
the first fault.

## CLI transcripts

The [command test](../test/air_cli.c) records exact input and both
streams for 35 invocations. For each of Empty and Diamond make a
proof, then verify the public input and proof with both the host
and the separate checker. Use the root from the other stream.
Success means exit 0, with [these bytes](AIR.md#local-streams).
The checker receives no private input, file name or environment.

Two failures precede stream processing. Select `done` in Late.kiln
to see its exact checked prefix. Select the ordinary target
`noneNeeded` in [empty.kiln](../test/s5/empty.kiln) to see
AIR_NAME at 0:0 with empty definition, message `unknown circuit`
and hint `give a checked prove item in the file`. The counts in
order are 3, 3, 1, 0, 0. Both follow the checked refusal rule above.

For the other 27 refusals require exit 1, zero stdout bytes and
exactly `langc: CODE` and LF on stderr. The names below identify
the inputs or invocations in the command test. Use fresh files in
each run. The four changed roots in the statement use the first
nonzero XOR byte that gives a different first query position.
This fixes the first failure even when a query position repeats.

| CODE | Cases |
| --- | --- |
| AIR_LENGTH | short, extra, truncated, tail, cap, ninth, fileEOF, visitEOF, proofCap |
| AIR_FORMAT | format, hidden, upper |
| AIR_PATH | changed0 through changed3, root, salt |
| AIR_WITNESS | valid, visit, tool, beforePrivate |
| AIR_FILE | large |
| AIR_CONSTRAINT | early |
| AIR_OUTCOME | outcome |
| AIR_HEADER | header |
| AIR_RESIDUE | residue |

## Live inputs and work

The [live test](../test/air_live.c) replaces only the example
tool digest before checking the diamond. It inspects all initial
action records and blobs. Use a dry prediction before each live
and clean run. Use the fixed order `+0-0+1-1+2-2+3-3` and the
observed order as separate model inputs with common choices.
Check the store, trace summary, files, digests, logical decisions,
process counts, worker storage and every event boundary. Each
clean run uses a new tree. Compare the result store separately
from retained older cache entries.

The masks below use bit i for slot i. There are no blocked slots.
For the tool case use the second executable with the same outputs.
Only Warm uses digest mode. In the other four cases the AIR hashes
the file bytes. All cases use the OS random source.

| Case | Source bytes | Entries before | Will | May | Predicted hit | Executed | Actual hit |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Diamond | A, B#old | 0 | 1 | 14 | 0 | 15 | 0 |
| Cutoff | A, B#new | 4 | 2 | 8 | 5 | 2 | 13 |
| Warm | A, B#new | 5 | 0 | 0 | 15 | 0 | 15 |
| Tool | A, B#new | 5 | 1 | 14 | 0 | 15 | 0 |
| Contents | ZY, C# | 0 | 1 | 14 | 0 | 15 | 0 |

The last case uses a separate initial tree. Its outputs are ZY,
ZYC, ZY and ZYCZY. Keep all nine entries after the tool test.
That next snapshot exceeds the profile. Never trim it for a proof.
In all there are ten predictions, 20 model runs, 13 live starts,
20 clean starts and 189 checked event boundaries.

For Diamond and Contents compare the exact public bytes except
for the source and output commitments. Both of those must differ.
Use the same committed plan and empty cache. Fix k, mode, options,
tool, decisions and discovery choices. Use new prover coins.
Require 1127 used rows, 2048 padded, 484 trace inversions, 816
file cells, 984 Keccak rounds, 7744 transforms, 16384 off-domain
checks of 6217 identities, 131056 leaves, 32760 folds, 2048
openings and 7227856 proof bytes. The domain audit also checks
all 2048 rows. Record entropy, elapsed time and peak resident
memory separately. No timing equality is assumed.

For an independent check use just the public bytes and external
root. The separate C99 reference specializes to the four-rule
diamond. It derives these row offsets from the checked plan.

| First row | Region |
| ---: | --- |
| 0 | Blinders and eight records |
| 9 | Six files |
| 165 | Four commands of 145, 167, 142 and 161 bytes |
| 369 | Plan commitment |
| 420 | Two leaves, one parent and the source commitment |
| 524 | Cache commitment |
| 650 | Keys and output bindings |
| 1008 | D |
| 1059 | Distinctness |
| 1087 | Lookup comparisons |
| 1119 | Visits |
| 1127 | Padding |

For a public cell at subgroup point h the reference uses
product(1+(x/h)^(2^j))/2048 over j from 0 through 10. This
is the geometric sum divided by 2048. It is 1 at h and 0 at
the other subgroup points. Generate the Keccak constants and
rotations by recurrence. Evaluate the residuals in the order
below and combine in reverse by Horner evaluation. Compare with
the sum of the six parts weighted by (x^m-1)x^(jm).

| Identity numbers | Group |
| --- | --- |
| 1 to 2838 | Row selection, bits and inactive cells |
| 2839 to 3719 | Hex, file padding, secrets and fixed bytes |
| 3720 to 5959 | Parity and permutation |
| 5960 to 6004 | Entry, equality and count |
| 6005 to 6079 | Legal visit and both boundaries |
| 6080 to 6217 | Initial sum, inverse columns and next sum |

On each proof check 128 signed quotient equations, 2048 paths,
24320 leaf and parent hashes and 768 folds. Keep the private
reference separate from the native tests. The reference checks
these five cases only.

## Ideal experiment

The [algebra test](../test/air_oracle.c) uses two deterministic
polynomial assignments. Interpolate the change of masks so that
one base and one extension column agree at 256 distinct signed
and rotated points. Preserve their separate subgroup values.
At 128 unshifted points hold the weighted quotient fixed.
Translate the five masks to match all six part openings. Use
one combined polynomial and solve for R in each assignment.
Check those R openings and 576 folds against the coefficient
recursion. This finite test contains no commitments or hash
transcript. It proves no distribution or security claim.
