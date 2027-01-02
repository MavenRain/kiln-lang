# Working on kiln-lang

Kiln targets builds with typed inputs and outputs, content-hash
invalidation, bounded parallel runs and proofs of each run. See the
[README](README.md) for the task table and funding link. Treat the
[request](docs/USER-ASK.md) as final. Read the [design](docs/DESIGN.md)
and the current slice of the [plan](docs/PLAN.md) before a change.

## S10 interface

- `build/langc --version` prints `kiln-lang 0.0.0 (S0 stub)`.
- `build/langc fmt FILE` prints [canonical text](docs/SYNTAX.md).
  `build/langc fmt --check FILE` is silent on success. A difference
  gives `FMT_DIFF`. Neither command edits the file.
- `build/langc check --json FILE` writes one `kiln-check-v1` line.
  `counts.parsed` includes imports. Files with no items pass with zero
  counts. The checker reads and prints the whole syntax first. It
  resolves imports before checking declarations. Count only the checked
  prefix in `typed`, `laws_discharged`, `tests_passed` and
  `circuit_rows`. The first
  fault stops the check. A law needs a complete witness. A test or
  Bool contract must give true. A path contract needs a complete
  witness and adds only to `typed`.
- Use [the S4 guide](docs/STORE.md) for `add`, `update`, `rename`,
  `export`, `query` and `--db FILE`. Keep one SQLite file, `kiln.db`.
  Hash the canonical resolved form with SHA3-256. Use hashes for
  dependencies and name rows for live references. Keep pins fixed.
  Accept only checked definitions. A parsed item proves nothing.
- `build/langc plan FILE TARGET` checks the full file. On success it
  prints one `kiln-plan-v1` line with the names, representative keys,
  direct needs and batches. Resolve the target in the file. On a
  refusal keep the check format and the first error on standard error.
  Never start an action while planning.
- Run the full affected set of tests, contracts, laws and circuits on update.
  Reuse a caller's typing only if all required types still match
  and the check did not depend on a changed value. Report failed
  and blocked obligations. Commit all tables or roll back all.
- See [the kernel guide](docs/KERNEL.md) for types, normalisation by
  evaluation, paths, transport, hcomp, limits and diagnostics. Check
  a line at a fresh dimension and at both ends. Keep each face check,
  intersection and conversion within the item budget. Give
  `CHECK_FUEL` on exhaustion.
- Scan errors are `LEX_CHAR`, `LEX_STRING` and `LEX_HASH`. Parse errors
  are `PARSE_EXPECT`, `PARSE_DEPTH` and `IMPORT_ORDER`. Size limits give
  `LIMIT_SIZE`. The item `prove` requires a name, a type and a body.
  Keep the two former reservation fixtures as exact syntax refusals.
- Apply [F1](docs/F1.md). A signature needs a checked table for each
  field. Check every product triple and all the observations at each
  depth. Count only reachable cell images or distinct behaviour
  classes. Keep `classes Q` symbolic until a request for digits.
  Preserve each capacity in its presentation. Keep data in quotients
  and functions in Pi. A name in a signature is local to that signature.
- Preserve neutral arguments in evaluation and readback. Never infer
  that two open keys differ just because they fail conversion. For
  Tw(M), multiply left coordinates in order and right coordinates in
  reverse order. Keep [Tw(2)](test/s3/tw2.kiln) a definition over I.
  The primitive proposal stays in S16. There is no primitive reversal.
- Follow [the build guide](docs/BUILD.md) for `tool`, `rule` and
  `target`. Preserve roots, capacities and validated labels. Keep the
  first slot of each distinct action as its finite key. Retain the S3
  RuleSet and Trace. Check a Run before projecting its trace. Require
  a checked path for a law. The graph sweep is separate evidence.
- The pure model takes sources, previous successes, a legal event
  word and explicit outcomes. Compare B7 on the same snapshot with
  the same choices. A1 limits reads. A2 is needed for repeatability.
  Keep that executor independent of the file runner. Keep the
  Makefile and compare the checked build byte for byte with a fresh
  build after changes. No full model or canonicity
  claim is available. Glue, univalence and local truncation are open.
- Require exit 0 for success and 1 for a refusal. A file fault (`IO`)
  or a usage error exits 2. A usage error gives no JSON.
- Use [file builds](docs/RUN.md) for `--root DIR` with `dry-run`,
  `build`, `explain`, `impact` or `perform`. Finish checking before
  opening the action tree. A dry query must start no process and
  write no file. Use the first slot for a finite graph key. Use
  ActionKey and the canonical fields for a persistent key. Keep
  code, content, action records and user output projections distinct.
  Recheck tool and input bytes. A consumer needs a completed result
  in this run. Never publish after an error. Replay the journal
  before a new build or a direct effect. Exit 130 on SIGINT.
- Keep the effect result indices and all cases. Preserve the
  read-only input copies and verify the output set and discovery
  record. On macOS A1 is an assumption. A repeat check samples A2.
  Keep the B9 and B11 paths and their eligibility hypotheses. Keep
  the B12 return to a retained key and the B13 early interrupt.
  Do not change a law to remove either counterexample.
- Follow [the worker contract](docs/WORKERS.md). Use k from the
  checked target. Limit both occupied lanes and owned groups to k.
  Keep repeat starts separate. Freeze known misses. Check each
  readiness transition and each producer success. Preserve the first
  observed failure, stop and keep-going, interrupt grace, group
  cleanup and the single commit point per action.
- Keep `check --memory FILE TARGET` free of file actions. Check the
  storage arithmetic and the first excess. Account for any change
  in object layout or stack use. Check the package bounds and bind
  all members to the content key. State the host assumptions.
- For the [S8 C component](docs/PROOF.md) use canonical residues
  and an exact proof length. Supply the expected root separately.
  Keep proof bytes out of the content and action key formats.
  Keep deterministic tapes in tests. Do not reuse prover masks.
  A checked path, schedule or file comparison gives no evidence
  of zero knowledge.
- For [S9](docs/AIR.md) compile a checked graph before counting its
  padded rows. Only a complete file can supply a circuit to
  `prove FILE NAME`. Keep the statement and main root external to
  the proof. `verify ROOT` takes only the public stream. Derive
  selectors and lookup weights from the plan. Keep secrets, cache
  openings, traces, proof masks and salts out of public inputs and
  diagnostics. Preserve the separate digest and byte modes.
  Keep [open hypotheses](docs/AIR-SOURCES.md) explicit. S12 needs
  linked run records and replay protection.
- Follow [the native guide](docs/NATIVE.md) for
  `build/langc build FILE TARGET -o OUT [--tcc PATH | --c99]`. Keep
  the word order. Check the full file and resolve the target before
  the compiler starts. On a refusal write no OUT. Never start an
  action or open a build tree in this command. Change OUT only by the
  last rename. Keep the order of the first errors.
  `build/langc --root DIR build FILE TARGET` is a different command.
- A native runner contains the plan. It takes no FILE, no TARGET and
  no `--db`. On an equal start tree keep its reply, stderr, exit
  status, tree and store equal to those of `langc --root DIR`. For a
  correct command line, the reply for an unknown location is the one
  permitted difference. Each program has its own usage text.
  Equal plans must give equal source bytes.
- The runner code is the text of nine source units. Do not edit
  src/native_text.h by hand. After a change to one of those units or
  its headers run `make build/native_text.h TCC=tcc` and copy the
  result to src. Put no project include in a conditional block there.
  In new runner code pass a struct by pointer and use no designated
  initializer.

## Gate

Run `make check TCC=tcc`. Require exit 0, `s0 gate: ok`, `s1 gate: ok`,
`s2 gate: ok`, `s3 gate: ok`, `s3 matrix: ok`, `s4 gate: ok`,
`s5 gate: ok`, `s6 gate: ok`, `s7 gate: ok`, `s8 gate: ok`,
`s9 gate: ok`, `s10 gate: ok` and `s11 gate: ok`.
Use `make -B check TCC=tcc` for a fresh build.
Set `S6_WORK` to an existing private test directory
to keep generated file trees outside the build directory.
TinyCC builds the C99 host and C tests with `-Wall -Werror`.
Install the SQLite 3 header and library. Give each check input an
exact `.expected` JSON line.
Use `.bad` for a syntax refusal. Use `.kiln` for each printable file,
including type refusals. S1 uses a `.fmt` file. From S2 on the input is
canonical unless a `.fmt` file gives the expected text. The gate
formats every `.kiln` file under `test/` twice and compares bytes.
Check `fmt --check` on the original and on the fixed point.
It checks the exit and counts even for a successful nonempty file.
It checks the JSON and the error line against the same expectation.
It also checks the item budget, file arena and finite storage.

`make matrix TCC=tcc` runs the independent finite comparisons. The
C test generates Kiln inputs. It checks small tables, both context
actions, cell products, all bounded query words in the test family,
sets, schedules and counts. It compares the exact JSON, exit and
diagnostic text and the formatter fixed point. The totals in
`test/matrix.expected` are in accepted and refused order. Keep these
counts separate from the fixed files and their discharged laws.

Use `make digest TCC=tcc` for fixed SHA3-256 vectors. Use
`make store-test TCC=tcc` for the store checks. Both are part of
`make check`. Use a fresh database for each case. Compare the
preview with the result. Check all tables on a failed update. Test
rename with different caller counts. Copy a closed database, export
to text and check the result in a fresh process. Keep the S2 and S3
limits and the separate lattice evidence in each handoff.

`make model-test TCC=tcc` is part of `make check`. Use checked
targets and explicit model inputs. Predict before each run. Compare
the output maps, traces, misses, hits and typed failures. Keep counts
for fixture laws, replay, domain cases, graphs, plans and legal event
words separate. Check every labelled dependency matrix through four
keys at k = 1, 2 and 3. Include loops and the empty graph. The sweep
does not prove a general law or a run of a real tool.

The S6 gates are `act-test`, `run-test`, `cli-test` and `graph-test`.
They run as part of `check`. Test each result arm, the exact limits
and the first excess. Identify each injected fault. Give a dry
prediction before a file build. Compare cold, reused and clean
results by outcome, key, bytes and digest. Count process starts
separately from visits and model events. Check both inclusions
in B13 separately. Test interruption before and after commit and
replay twice. Preserve the S5 exhaustive schedule check. The S6
graph gate uses one fixed order per accepted matrix and worker
count and compares the observed visits with that order.

The S7 gates are `worker-test`, `worker-cli`, `memory-test`,
`worker-graphs` and `self-test`. Use both the fixed model order
and the observed word for each S7 graph comparison. Keep real
starts, repeat samples, injected cuts and simulated outcomes separate.
Check the compiler from the Kiln target on the older gates. Keep
source order, headers, compiler image, flags and link inputs equal.
No digest comparison or scheduler test proves a real run.

Run `make proof-test TCC=tcc` for S8. Test the verifier without the
prover first. Compare the prover with the [fixed vectors](docs/PROOF-TESTS.md)
before a round trip. Keep raw hashes, tree paths, challenges,
polynomial checks, parser counts, proofs and refusals separate.
Check both a fresh source and injected failures. Keep the exact
first status, empty output streams and no partial result. Review
the [mask and transform assumptions](docs/PROOF-SOURCES.md).
Use `s7-check` for all earlier gates on the Kiln-built executable.

Run `s8-check` for those gates and the S8 components. For S9 use
`air-test`, `air-rows`, `air-proof`, `air-streams` and `air-live`.
See [the test guide](docs/AIR-TESTS.md). Keep the separate public
link, test tapes, altered equations with valid paths, OS proofs
and live builds distinct. Keep the Makefile independent of the
checked action. The input package now has 47 C files, 16 headers
and host.inputs. All 64 members are in use. src/native_text.h is one
of the headers. The package text is in src/stage.c and has no header.
A new file needs a free place first.

Run `s9-check` for all gates through S9. For S10 use `native-test`,
`encode-test`, `pair-test`, `cli-native` and `worker-native`.
`s10-check` runs the S9 gate and then these five targets. For S11 use
`export-test` and `compdb-test`. `s11-check` runs `s10-check` and then
these two targets. `make check` runs `s11-check`, `s12-mcp-test`,
`s12-http-test` and `s12-size-test`. The last three make no real proof.
They test the MCP and HTTP servers, the program `measure`, the two
output files and the session circuit sizes. Do not start `make check` or
`s12-size-test` while a measurement uses the same `build/measure`.
`s11-tools` runs the
exports in Ninja, GNU Make, make 3.81 and Nix. Give it the absolute path
of each tool, as [the export guide](docs/EXPORT.md#tests) shows. Some
hosts lack these tools, so `make check` does not run it. Write an expected
export by hand from the guide, never from exporter output.

`s10-sweep` runs `native-runners` and then the full sweep of the native
plan table. It takes more than 40 minutes, so
`make check` does not run it. Take expected bytes from a hand
calculation or a separate program, never from the emitter under test.
Keep proofs, checked programs, model comparisons, native runs, VM runs
and emulation separate. Record the host and toolchain of each run.
Native runs exist only on macOS arm64 with TinyCC. There is no Linux
evidence for S10.

## Changes

- Give each operation one canonical spelling.
- Follow the [slice rules](docs/PLAN.md) for work and handoffs. Use
  Errand for scripts. Check the laws before the implementation. Use
  TinyCC for the C99 host and C tests.
- Write the law or expected output first. See the intended refusal. Then
  implement the change and run the gate again. Never relax the law.
- Use the most precise type for `Path` and the exact family for `PathP`.
  Keep related observations in one outer `Path` when the inputs agree.
- Cover each new diagnostic with a fixture and expected output.
- Use plain ASCII and simple English. Remove trailing white space. Leave
  the verbatim request alone. Keep local paths out of the repository.
- Use the defaults in design section 13 while NAME and DECIDE-1 through
  DECIDE-13 are open. Change the docs first if the owner changes a
  default. DECIDE-13 has no default. Keep zero knowledge in S8
  (proof primitives), S9 (Kiln steps and `prove`) and S12 (a proof
  for each run). Record any missing evidence.
- Leave work local and unstaged for `o[...]`. Only an explicit
  `oo[...]` requests staging, review with ctxcat-review and Parley
  (at most 7 findings and 56 agents), fixes, `git commit -s` and a
  push to origin main. Include the actual reliability line. Use no
  Co-Authored-By or Generated with line.
- Wait for an explicit instruction before publication, registry
  submission, deployment, payment setup or a campaign.

## Funding

This work is open infrastructure for agents that need verifiable correctness. Sponsor it at https://github.com/sponsors/MavenRain.
