# kiln-lang plan (S0, 2026-12-21)

Read the [request](USER-ASK.md) and the [design](DESIGN.md). S0 is the
seed. The rows give the scope and gates of each slice. The checked
S3 fragment is in [F1](F1.md). See [the S4 guide](STORE.md) for the
checked store, commands and transaction rules. See [the S5 guide](BUILD.md)
for the literature, build presentations, laws and reference executor.
Use [the S6 guide](RUN.md) for the file runner and its evidence.
Use [the S7 guide](WORKERS.md) for the worker policy, memory bound
and checked build of the compiler. See [S8](PROOF.md) for the
component protocol, [references](PROOF-SOURCES.md) and
[vector and error checks](PROOF-TESTS.md).
See [S9](AIR.md), its [sources](AIR-SOURCES.md) and its
[test guide](AIR-TESTS.md) for bounded proofs of Kiln steps.
See [S10](NATIVE.md) for native runners, the C99 output and the
missing platform evidence.

## Rules for each slice and handoff

- Use the shell only for `errgrep` or `langc run` and `langc check`
  on an Errand script. No command chains, pipes, substitutions or
  environment prefixes. Put two or more commands in one Errand script.
- Write laws first. For example, use `def lawNAME : Path T LHS RHS := refl`.
  Run `langc check --json` and confirm the intended refusal. Implement
  the behaviour above its law. Check again until it passes. Never
  weaken a law.
- Use the most precise type for `Path` and the exact family for
  `PathP`. Bundle related observations with the same inputs in a
  compound type under one outer `Path`. Keep independent proofs
  separate. Report any primitive the language forces.
- Write expected results before code. Use the Makefile gate in S0 and
  Kiln fixtures as soon as S1 parses them. Keep old gates green. Give
  every new refusal a diagnostic fixture.
- Use TinyCC for the C99 host. Keep text in simple ASCII English with no
  trailing white space or local paths. Leave `USER-ASK.md` verbatim.
- Zero knowledge belongs in the core plan. Keep S8, S9 and S12 in every
  revision. Record incomplete evidence as a gap.
- Close a slice with a green gate. S0 has explicit instructions for a
  signed-off seed and a private push. For later slices wait for the
  owner's `oo[...]` instruction to review with Parley, fix findings,
  sign off the commit and push. Carry the rules into the next prompt.
- Each outward action beyond the private repository needs an owner go.
  This includes public visibility, any registry entry, deployment,
  payment configuration and a campaign.

## Slices

Each gate must exit 0. A refusal fixture passes only when its expected
status, position, code and hint agree. A simulator result cannot close a
Linux image gate.

| Slice | Deliverable | Gate |
| --- | --- | --- |
| S0 | Request, design, plan, README task table, AGENTS.md, licences and TinyCC stub. Private repository with Sponsors enabled. | `make check TCC=tcc` compares version, empty success, one-definition `NOT_YET` and a directory `IO` error. Require `s0 gate: ok`. Check private visibility, sponsor flag, main commit and tree. |
| S1 | Lexer, parser, grammar, canonical `fmt`, `fmt --check`, four import forms and `counts.parsed`. Reserve `rule`, `target` and `tool` for S5 and `prove` for S9. | Check all syntax forms, comments, order, depth and size limits. Print valid files twice and compare bytes. Refuse nonempty parsed input until S2. |
| S2 | Kernel core: universes, Pi, normalisation by evaluation, definitional equality, Dedekind interval, Path, PathP, transport and hcomp on the finite fragment. | Check computation and boundary laws, exact `laws_discharged`, type refusals and `CHECK_FUEL`. |
| S3 | F1: cell and cocell signatures, finite monoids, Tw(M), defined Tw(2), fold, observe, symbolic counts, derived types, and the `RuleSet` and `Trace` presentations. | Check both context actions, idempotence and commutation in `RuleSet`, commutation of independent actions in `Trace`, counts and finiteness refusals. |
| S4 | SQLite store, SHA3-256 DAG, modules, import resolution, `add`, `update`, `rename`, `export`, queries, contracts and atomic update. | Measure typing reuse and one-row rename. Check cycles, ambiguity, the affected preview, changed bodies with stable types and rollback of every table on a failed obligation. |
| S5 | Build model 1: Root, Loc, Digest, Tool, Cmd, Rule and Graph as quotients. Static refusals `CYCLE`, `DUP_OUTPUT`, `MISSING_INPUT`, `OUTPUT_IN_SOURCE`, `WRITE_UNDECLARED`, `CAP_EXCEEDED`. Laws B1 to B7 in the kernel. A pure reference executor and `plan`. Begin with a check of the build-systems literature. | Run the domain checks below on the reference executor. Each refusal has a fixture that names the rules and locations. |
| S6 | Build model 2: typed filesystem and subprocess effects, content store, action cache, keys, invalidation, early cutoff, discovered inputs, `dry-run`, `explain` and `impact`. Laws B8 to B16. | Run the domain checks below on real files. Compare each run with a clean build. Test each `FsErr` and `ProcResult` arm. |
| S7 | Scheduler: k workers, deduplication, `stop` and `keep-going`, interrupt, static memory bound. Self-hosting: Kiln builds `langc`. | Check the in-flight bound, single run of each key and equal stores for k = 1, 2, 3. Interrupt at each phase. The Kiln build and the Makefile give the same bytes. |
| S8 | Zero knowledge 1. Begin with a literature and source check. Implement the proof field, hashes, Merkle commitments, transcript and zero-knowledge FRI in C99. | Record sources, parameters and assumptions. Cross-check vectors and reject altered commitments and invalid openings. Review masking and the BCS hypotheses in the QROM. |
| S9 | Zero knowledge 2. AIR for Kiln steps (key derivation, cache lookup, schedule validity, output binding), LogUp, `prove` and host `verify`. | Two runs of one plan with different file contents give the same trace shape, work and proof size. Reject a wrong key, a hit with no cache entry, a schedule that breaks B4 and an altered output digest. |
| S10 | Target 1: native runner from TinyCC on macOS arm64, Linux x86_64 and Linux aarch64, and C99 output. Begin with a check of the TinyCC back ends. | Same emitted bytes for the same plan. Runner and reference executor agree on all domain checks. Record the host and toolchain of each platform run. |
| S11 | Exports: Ninja, POSIX Makefile, compile_commands.json with a JSON graph, and Nix derivations. Guarantee header and `EXPORT_UNSUPPORTED`. Begin with a check of each format. | Run each export on the fixtures with the pinned tool and compare output digests with the native runner. A fixture for each refusal. |
| S12 | Zero knowledge 3. A proof for each run: statement, session proof, links to proofs of cache entries, proof file, `verify` as MCP tool and HTTP route, and a size table. | Verify each domain check run. Reject a replayed or altered proof and a broken link. Tabulate rows, proof bytes, peak memory and time against the number of actions. |
| S13 | Target 2: WASI runner and WASI actions as sandboxed tools. Begin with a pinned toolchain check. | The runner gives the same stores as the native runner. A WASI action that reads an undeclared file fails with a typed outcome. |
| S14 | Target 3: Remote Execution API v2 client and worker. Begin with a check of the protocol source. | A remote hit gives the same outputs as a local run. Check time-outs, missing blobs, malformed replies and a lost worker. |
| S15 | Target 4: Solo5 unikernel as content store, action cache and coordinator, with `--sim`. Begin with a pinned Solo5 source check. | Compare host and image traces. Test low memory and broken connections. Link and boot on Linux, and record the toolchain and host. |
| S16 | Full Glue and univalence, local truncation and the proposed primitive Tw(2). | Check inverse and transport laws for rule sets, traces and locations. Compare reduction with defined Tw(2). Keep K1 open without a model argument. |
| S17 | SKILL.md examples g1 to g5, TinyCC `langc mcp` stdio tools and `docs/TOKENS.md`. | Run each example and replay tool requests and errors. Compare equal builds in Kiln, Python, Rust and Make with a fixed tokenizer. |
| S18 | Publication: funding files, llms.txt, OpenAPI, a priced x402 route, MCP registry entry, AgentFund milestones and measurement. | Validate metadata locally. Test the 402 price and paid response with fixtures. Record approval per outward action. Measure actual calls and payments only after approved deployment. |

## Domain checks for S5, S6 and S7

- Diamond: rules a, b, c, d with b and c reading a and d reading b and
  c. The two serial orders and the parallel order with k = 2 are one
  `Trace` class and give equal stores. With k = 1 no two actions
  overlap.
- A rule declared twice with the same key runs once. Both names give
  the same outputs.
- Two rules that write one output: `DUP_OUTPUT` at check. A cycle of
  two rules: `CYCLE` with the cycle in the hint.
- An edit of a comment in a source of b that gives the same object: b
  reruns, d does not (early cutoff). `explain` for d gives `Hit`.
- A change of file times only: nothing runs (B16).
- A new tool digest: each rule with that tool reruns. `explain` names
  the tool.
- An action that writes an undeclared file, or omits a declared output
  after exit 0: a typed failure. The cache records nothing for it.
- An interrupt during an action: no partial output in the cache. The
  next run gives the result of a clean build.
- `dry-run` before each case above: will-run is a subset of the
  executed set, which is a subset of will-run and may-run together.
- All graphs of up to four rules with k from 1 to 3 agree with the
  reference executor. Exhaustive small cases supplement the general
  laws.
- Repeat the diamond, the cutoff case and the tool change in S9 and S12
  with a proof.

## S6 findings for the next gate

Retain the statements in design section 6. The [reuse laws](../test/s6/Reuse.kiln)
are paths over eligible cache lookups. The C checks of a real run
are separate evidence. The [file tests](../test/run.c) refute two
unconditional readings. With both successes retained, A, B, A
changes the key twice and runs twice in total. An interrupt after
one of two known misses starts can leave the second one unstarted.
Keep the cache history and the completion condition explicit in
S7. See [the law table](RUN.md#laws-and-evidence) for the evidence
and the owner decisions still needed. S8, S9 and S12 stay in scope
as core proof work. No S6 test supplies a proof of a real run.

## S7 findings for the next gate

Keep [the S5 reference](BUILD.md#pure-reference-execution) independent.
The [worker tests](../test/workers.c) observe real processes. The
[graph tests](../test/graphs.c) also compare fixed and observed
orders on the same source and tool responses. Keep the kernel paths,
finite model comparisons and host observations separate. No C test
supplies the general local rank equations in B7stores.

The worker bound includes repeat processes. Each repeated action
occupies one lane. Keep both B13 inclusions separate. With one worker
and two misses, early failure under stop starts only the first key.
Keep-going starts the independent second key. Neither policy can
start a failed producer's dependents. An interrupt can leave a
prefix under either policy. Keep the B12 retained-key example.

The compiler target uses the declared source package and a measured
tool digest. Keep a matching fresh Makefile build for comparison.
Stable host files and tool behaviour remain assumptions. In S8 check
the literature, sources, parameters, independent vectors, masking
and the BCS hypotheses in the QROM. Keep S9 and S12 in the core
plan. They still need evidence for the diamond, cutoff and changed
tool, including the links between a cache hit and its earlier proof.

## S8 findings for the next gate

The C verifier checks a masked word against an expected commitment
and public value. It runs without the prover. The gate checks all
eight supported sizes. It includes two transcripts with valid
authentication paths and false equations. Test the full record,
including the final constant. A valid path alone cannot decide it.

The masking argument covers honest public coins and a bounded
number of oracle answers. The transfer to the exact hash chain,
private authentication paths, a supplied root and the QROM remains
open. The present bounds do not establish the 128-bit target.
Keep DECIDE-6 open. Do not infer security from the C tests.

The S8 findings call for the S9 AIR for key derivation, cache lookup, scheduling
and output binding, LogUp, `prove` and a host verifier. Bind the
public plan, sources, tool digests, k, cache commitment, outcomes
and outputs. Check shape on one plan with different contents.
Keep digest witnesses separate from bounded file hashing inside
the proof. Repeat the diamond, early cutoff and tool change with
proofs in S9 and S12. S12 needs linked proofs of hits, replay
checks and cost measurements. Keep both B12 and B13 questions.

## S9 findings for the next gate

The checker compiles a closed graph and counts the padded rows
of each complete `prove` item. The [host](AIR.md) uses LogUp
to bind byte reads to suppliers. It checks Keccak, both key
formats, lookup against the initial cache, logical visits and
output bindings. Use the public statement and a separate initial
commitment. A checked circuit alone gives no proof.

The [live checks](AIR-TESTS.md) cover the diamond, cutoff, complete
reuse, changed tool and changed contents. Compare the same common
choices in the pure model, actual run and clean run. In the two
cold cases the plan and empty cache commitments agree. The source
and result commitments differ. Each has 1127 used rows, 2048 padded
rows and 7227856 proof bytes. Check work counts separately from
time. False keys, hits, visits and output bindings fail even with
valid tree paths.

The host must check eligibility, availability, success, repeat
results and publication. Preserve the assumptions for B7 and B8
and the B12 and B13 counterexamples. Keep the [security gaps](AIR-SOURCES.md)
open. S9 accepts replay. In S12 repeat the three proof cases,
check use records and links, and compare aggregation with linked
session proofs. Measure rows, bytes, time and peak memory by action
count. Keep the proof file, MCP and HTTP work there.

The checked build now fills the 64 member package. Keep the
Makefile and the response order. For S10 begin with the TinyCC
back ends, retain C99 and record each platform actually tested.
Do not infer Linux behaviour from a macOS run.

## S10 findings for the next gate

On 2026-12-23 the full gate `s10-check` passed on macOS arm64 with
TinyCC, after a fresh build. `s10-sweep` also passed there. It counted
270 runs of 90 compiled runners, 1719 accepted graphs, 196482 cyclic
graphs, and 5157 file predictions and runs. S10 has no release.
The [native guide](NATIVE.md) gives the commands, the emission rules,
the limits and the tests. Native runs exist only on macOS arm64 with
TinyCC. There is no evidence for Linux x86_64 or Linux aarch64. Those
parts of the S10 row stay open. A run in a VM or by emulation does
not close a native Linux gate.

langc writes the plan table and the text of nine source units into
one C99 file. TinyCC compiles that file to the runner. With `--c99`
the file is the result. The [encoder test](../test/s10/encode.c)
compares the plan table with the bytes of a separate encoder. The
[pair test](../test/s10/pair.c) compares the trees and stores of langc
and a runner. It has no expected bytes for a store, so two equal wrong
stores can pass. The [graph test](../test/s10/graphs90.c) compares 90
compiled runners with the model. Only `s10-sweep` runs it. These tests
are not proofs.

The S10 row requires agreement on all domain checks. The comparison
of a runner with langc has no test yet for three workers, an alias, a
comment edit that gives an equal object, a new runner after a new
tool, discovery, packages or a damaged journal. SIGINT to a runner
also has no test. Compare this list with the domain checks above
before a claim of agreement.

The self-build package stays at 64 members. src/native_text.h is a new
header. S10 removed src/package.h, and its text is now in src/stage.c.
A new source file needs a free place first. For S11 begin with a check
of each export format. Compare the output digests of each export with
the native runner, and name the platform. Keep S12 in the core plan.

## S11 findings for the next gate

`langc build` writes a checked plan as a Ninja file, a Makefile, a Nix
expression, a JSON graph or a compile database. The
[export guide](EXPORT.md) is the contract. `export-test` compares each
format with files that were written by hand from that contract. It also
tests the replies, the refusals and the old file after a refusal.
`compdb-test` starts each entry of a compile database one time.

On 2026-12-23 the exports ran on macOS arm64 in Ninja 1.13.2, GNU Make
4.4.1, make 3.81 and Nix 2.34.4. The outputs were equal to those of the
native runner. There is no run on Linux. These runs are not proofs, and
they do not show that a tool keeps the Kiln laws.

Ninja, Make and Nix refuse packages, discovered inputs and
nondeterministic tools. Make also refuses an action with two or more
outputs, and it has no early cutoff. An exported file writes no Kiln
journal or store entry. Thus S12 has no run record for it.

## Open decisions

See [DESIGN.md section 13](DESIGN.md#13-open-decisions) for NAME and
DECIDE-1 through DECIDE-13. Track the risks in section 14. Report
pending choices and missing evidence at every handoff.
