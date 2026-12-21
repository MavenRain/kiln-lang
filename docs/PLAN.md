# kiln-lang plan (S0, 2026-12-21)

Read the [request](USER-ASK.md) and the [design](DESIGN.md). S0 is the
seed. The other rows describe future work.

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

## Open decisions

See [DESIGN.md section 13](DESIGN.md#13-open-decisions) for NAME and
DECIDE-1 through DECIDE-13. Track the risks in section 14. Report
pending choices and missing evidence at every handoff.
