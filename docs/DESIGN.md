# kiln-lang design (S0 draft, 2026-12-21)

Claude chose the working name. The owner can change it (NAME in
section 13). Source files use `.kiln`. This draft states the intended
language. Only the S0 stub exists. Statements about outside systems
(file formats, protocols, proof-system results) come from memory. The
slice that uses each one starts with a check of the source.

## 1. Summary

Kiln is a total, univalent, cubical language for builds. A Kiln program
declares rules with explicit typed inputs and outputs. The checker
refuses a program that could fail at run time: a cycle, two producers
for one output, a read without a cap, a process without a time-out, a
write outside the declared outputs, or a step without a bound. A
condition in the environment (a missing source file, a tool that exits
with a nonzero code, a full disk) is a typed outcome that the program
must handle. It is not a run-time error.

The runner gives each action a key: a hash of the command, the tool
digests, the environment and the input contents. It runs only the
actions whose key is not in the cache. It runs them in an order that the
graph allows, with at most k actions at a time, and each key at most
once in a run. A dry run gives the plan without effects. An explanation
gives the typed reason for each planned action. Each run makes a
hash-based zero-knowledge proof of its Kiln steps.

The one type former is a first-class finite observational quotient of a
cell monad, or of its dual. Build values use it directly. In a rule set,
a repeated rule adds nothing, so deduplication is the equality of the
type. In a schedule, independent actions commute, so a parallel run and
a serial run are the same element.

## 2. Requirement map

| R | Request | Section | Slices |
| --- | --- | --- | --- |
| R1 | Refuse each program that could cause a run-time error | 5.8, 6 | S2 to S7 |
| R2 | TinyCC is the host compiler | 7 | S0 on |
| R3 | One type former: finite observational quotients of cell monads and duals | 3 | S3 |
| R4 | Univalent, Dedekind, cubical kernel; Glue, computational paths, local truncation; twisted interval; twisted finite monoids | 4 | S2, S3, S16 |
| R5 | Make replacement: explicit inputs and outputs, content-hash invalidation, scheduling and deduplication, bounded parallelism, dry run, explanation | 5 | S5 to S7 |
| R6 | Proof-driven laws for graphs, scheduling, caching and invalidation | 6 | S5 to S7 |
| R7 | Import modules or definitions | 9 | S1, S4 |
| R8 | Typed filesystem and subprocess operations | 5.2, 5.3 | S6 |
| R9 | Suggested targets and owner-chosen targets | 7 | S10, S11, S13 to S15 |
| R10 | Zero-knowledge proof of each execution, post-quantum, no lattice | 8 | S8, S9, S12 |
| R11 | One portable file, hash identity, names as metadata, constant-time rename, text as input | 10 | S4 |
| R12 | Update as one checked transaction, typing reuse, all affected obligations, precise diagnostics and queries | 10 | S4 |
| R13 | Agent surface | 11 | S17 |
| R14 | Funding, payment and discovery | 12 | S18 |

## 3. The one type former (R3)

### 3.1 Parts

A presentation has a finite signature and a finite monoid. See
[Rule F1](F1.md) for the checked S3 fragment and its limits.

- `cell {send : Bool := gen {0, 1}}` gives a cell. Each cell is an
  operation with a finite arity type. The free monad on the signature
  gives trees of cells (histories).
- `cocell {read : Unit -> Bool := see {0 -> 0, 1 -> 1}}` gives an
  observation. The cofree comonad gives behaviours that answer the
  observations. S3 uses finite states and bounded queries.
- Give a finite monoid M and an image map from each cell to M.
  For a cocell give an answer and successor per state and argument.

`quot (cell S) by M` makes two trees equal when their images in M are
equal. `quot (cocell S) by M` makes two behaviours equal when they give
the same answers to all observations up to the depth bound of M. A
quotient is a value of the universe. A function can take a presentation
and give its quotient. Use `present (cell S) by M` or
`present (cocell S) by M` for the code p and `quot p` for its type.

### 3.2 Bidirectional observation

The twisted finite monoid Tw(M) has the pairs (l, r) of M as elements.
A pair acts on m as l m r. Contexts compose on both sides:
(l', r') after (l, r) is (l' l, r r'). The left part observes the past
of a step and the right part observes its future. Kiln uses the left
action for `explain` (why a step runs) and the right action for
`impact` (which steps a change reaches).

The computational interval is the twisted interval Tw(2). S3 defines it
from the Dedekind interval and checks its laws. S16 asks if a primitive
Tw(2) gives better reduction (DECIDE-2).

### 3.3 Rule F1 (finiteness)

Each presentation is finite: a finite signature, finite arities and a
finite monoid. Equality of quotient elements is decidable by images.
Class counts stay symbolic (`classes Q`) until a request needs digits
(`digits (classes Q)`).
Each capacity (rules, files, bytes, workers) is part of a type.

### 3.4 Derived types

The prelude derives Unit, Bool, `Fin n`, sums, products, Option,
`List n A` (at most n elements), `Bytes n`, `Word256` and finite maps
as presentations. Functions between finite types are kernel Pi terms.
S3 uses a finite label family and the monoid of writes for these
presentations. See [the image laws](../test/s3/images.kiln).

### 3.5 Build values as quotients

- `RuleSet n` has cell `add`. S3 uses keys in Fin n. S5 supplies
  the rules. The monoid is the finite set
  semilattice of action keys, which is idempotent and commutative. Thus
  `add r; add r` equals `add r`, and `add r; add s` equals
  `add s; add r`. Both are paths, not passes.
- `Trace n inputs` has cells `start` and `finish`. Two actions are
  independent when neither reads an output of the other. The monoid
  observes, for each action, the set of actions that finished before it
  started, restricted to its declared inputs. A partial history also
  keeps starts and finishes for composition. Two complete schedules
  of the same actions with the same observations are equal. A path
  in this type can show that a parallel run equals a serial run.
- `Graph n`: rules with derived edges. An edge goes from the producer
  of each input to its reader. The type carries a rank in `Fin n` with
  each edge going up. The checker finds a rank or refuses with `CYCLE`
  and names the cycle.

## 4. Kernel (R4)

- Universes `Type 0 : Type 1 : ...`, Pi, and definitional equality by
  normalisation by evaluation. Each item has a check budget. Exhaustion
  gives `CHECK_FUEL`, never a hang.
- The Dedekind interval: 0, 1, meet and join. There is no primitive
  reversal. Path, PathP, transport and homogeneous composition compute
  on the finite fragment.
- Glue types and univalence: an equivalence of finite types gives a
  path in the universe, and transport along it computes (S16).
- Local truncation `trunc n A` for a finite level n. Level -1 is the
  propositional truncation. Kiln uses it for "a valid schedule exists"
  without a choice of schedule.
- `law NAME : Path A a b := term` adds one to `laws_discharged` when
  it checks.
- Canonicity and a model for the full kernel are open (risk K1).

## 5. Build domain (R5, R8)

Use the [S5 build guide](BUILD.md) for the checked syntax, bounds,
assumptions and primary sources. Use the [S6 file guide](RUN.md)
for the effect labels, command forms, keys, journal and queries.
The following target uses the
[diamond rules](../test/s5/Model.kiln).

```text
import "Model.kiln"
target all : Graph 4 2 := graph 2 (cons a (cons b (cons c (cons d nil))))
```

### 5.1 Locations and digests

- `Root`: a named directory that the runner gets at start. Each
  location is under a root.
- `Loc r`: a normalised relative location. Segments come from a bounded
  alphabet, with no `..`, no empty segment, and bounded depth and
  length. Two spellings of one location are one element.
- `Digest`: SHA3-256 of the content (DECIDE-3). `Blob n` is content of
  at most n bytes.
- Kinds: a source is read only and has no producer. An output has
  exactly one producer. Scratch space is private to one action.

### 5.2 Typed filesystem

The effect signatures below are a sketch. S5 uses `digest hex` for
a value. S6 uses `fileDigest r l` and a streamed byte limit. Each
operation takes a checked rule r for its access list. See the
[exact result types](RUN.md#one-bounded-effect).

Effects are terms of `Act`, the build monad (a cell monad). Each
operation has a cap and a sum result.

- `read l cap : Act (Capped FsErr (Blob cap))`
- `digest l : Act (Result FsErr Digest)`, streamed with bounded memory
- `write o b : Act (Result FsErr Unit)`, through a temporary file and a
  rename, so a reader sees no partial output
- `list d cap : Act (Capped FsErr (List cap Name))`
- `remove o : Act (Result FsErr Unit)`, for a declared output only

`FsErr` has the arms `NotFound`, `NotPermitted`, `NotDirectory`,
`NoSpace`, `Io` and `OutsideRoot`. The checker refuses a write to a
location that is not a declared output of the current rule
(`WRITE_UNDECLARED`) and a read of a location that is not a declared
input (`READ_UNDECLARED`).

### 5.3 Typed subprocess

- `Tool`: an absolute program location and its digest at plan time. A
  new tool digest changes each key that uses the tool.
- `Cmd`: a tool, arguments, an environment, a working directory, a
  time-out and two output caps. An argument is literal text, an input
  location or an output location. The environment is an explicit
  finite map. Nothing comes from the parent environment.
- `spawn c : Act ProcResult` has five arms: exit (code, out, err),
  signal (number, out, err), spawn fault, time-out (out, err) and
  output over the cap. A rule maps each arm to success or a typed
  failure.
- The inputs and outputs of a rule come from the typed arguments of its
  command. A rule cannot pass a location that it did not declare.

### 5.4 Rules and the graph

A rule has a name (metadata), inputs, outputs, a command and a result
map. Static refusals: `CYCLE`, `DUP_OUTPUT` (two producers),
`MISSING_INPUT` (neither a source nor an output), `OUTPUT_IN_SOURCE`,
`CAP_EXCEEDED` (more rules or workers than the type allows).

Discovered inputs (for example C headers from a depfile) need a declared
superset. After a run, the runner records the discovered set, and the
next key includes the digests of that set. A discovered input outside
the superset is a typed failure of the rule. The law is: recorded set
is a subset of the declared superset.

### 5.5 Keys, cache and invalidation

- `key a = H(tool digests, canonical command bytes, environment, input
  digests in order, recorded discovered digests, output locations)`.
- The action cache maps a key to output digests and an outcome. The
  content store maps a digest to a blob. Both live under `.kiln/` in
  the output root and change only by atomic steps.
- For a target, the runner takes the lowest ready rank. A
  hit restores the outputs from the store when they are absent or have
  another digest. A miss runs the action.
- Early cutoff: when a rerun gives the same output digests, the keys
  downstream do not change and hit.
- Modification times never decide correctness. An optional memo from
  (device, inode, size, time) to digest only saves hashing. Proof mode
  turns it off.
- A failure is not cached as success (DECIDE-12).

### 5.6 Scheduler

- The ready set holds rules whose upstream rules succeeded. The runner
  starts at most k of them, where k is at most the worker cap of the
  type. Use the lowest rank, then the first slot of the key. This
  priority depends on the graph and keys only. Completions affect
  which actions are ready. Independent processes can finish in
  different orders. A hit can finish without a process.
- Deduplication: two needed rules with the same key run once. The
  second gets its outputs from the store.
- Failure: a failed rule blocks its downstream. Mode `stop` (the
  default) starts no new action and waits for the running ones. Mode
  `keep-going` runs each independent rule.
- Interrupt: stop starting, signal the children with a grace period,
  remove temporary files, keep the store consistent.
- Size the fixed state by the rule cap and the lane array by the
  checked k. The checker prints the bound. See [the S7 contract](WORKERS.md)
  for events, ownership, commit, grace, recovery and memory.

### 5.7 Dry run and explanation

- `dry-run TARGET` uses the current snapshot and spawns and writes
  nothing. It puts each rule in one class: hit, will-run (the key is
  known and misses), may-run (the key waits for an output that a rerun
  can change; early cutoff can still give a hit) or blocked.
- `explain LOC` gives the reason tree for the producer of LOC:
  `Hit key` or `Miss reason`. A reason is one of `NoEntry`,
  `SourceChanged loc old new`, `ToolChanged tool old new`,
  `CmdChanged`, `EnvChanged name`, `DiscoveredChanged loc`,
  `UpstreamChanged rule` and `Forced`. The runner compares the new key
  inputs with the last record for the rule.
- `impact LOC` gives the rules that a change of LOC can reach (the
  right action of 3.2).

### 5.8 Meaning of run-time error

A run-time error is an outcome outside the types of the program: a
crash, undefined behaviour in the runner, a fault with no arm, an
allocation above the static bound, a child process left running, a step
without a bound, or a partial output marked as complete. The checker
refuses each program that could reach one. Each condition of the
environment maps to a typed arm. Events that the program cannot see
(the operating system stops the runner, power loss) are outside the
claim. Atomic writes and a write-ahead log in the action cache make a
later run safe to resume.

## 6. Build laws (R6)

Assumptions: A1 hermetic (an action reads only its declared inputs and
its tool) and A2 deterministic (equal inputs give equal outputs). Laws
that need them take them as hypotheses in their types. The runner
checks what it can: staged inputs, the output set and an optional
second run (`--check-det`).

| Law | Statement |
| --- | --- |
| B1 | The graph is acyclic. |
| B2 | Each output has exactly one producer. |
| B3 | Each input is a source or an output. |
| B4 | A schedule starts a rule only after all its producers finished. |
| B5 | At most k actions run at one time. |
| B6 | Each key runs at most once in a run. |
| B7 | Under A1, all schedules that obey B4 and B5 give the same store. |
| B8 | Under A1 and A2, a successful build gives the output digests of a clean build. |
| B9 | An action runs only when its key misses. |
| B10 | Equal output digests after a rerun stop invalidation downstream. |
| B11 | A second run with no change runs nothing. |
| B12 | After a change of the source set C, the rules that run are exactly the rules whose key changes. |
| B13 | will-run is a subset of the executed set, which is a subset of will-run and may-run together. |
| B14 | Each executed action has one primary reason, and each reason holds in the snapshot. |
| B15 | An interrupted run records no incomplete output. A run after it gives the result of a clean run. |
| B16 | A change of file times alone runs nothing. |

Methods: kernel laws on the quotient types (B1 to B7, B9, B11), checks
of all small cases against a reference executor (all graphs of up to
four rules, k from 1 to 3), and run tests on real files (B8, B10, B12
to B16). The plan cites "Build systems a la carte" (Mokhov, Mitchell
and Peyton Jones, 2018) for correctness and minimality. S5 starts with a
check of that source.

The [file law table](RUN.md#laws-and-evidence) records the scope of
the paths and the file checks. Keep the statements above. A hit on
an older key refutes the consecutive-key reading of B12. Stopping
before a second known miss refutes the lower inclusion of B13 on
arbitrary prefixes. These two issues need owner decisions. A1
alone also cannot supply repeatability for B7.

## 7. Compilation targets (R2, R9)

The host is `langc`, C99 built by TinyCC with `-Wall -Werror`.

Base targets (suggested):

- T1, native runner. `langc build FILE TARGET -o RUNNER` emits C99 for
  the checked plan and the runner core and compiles it with TinyCC.
  Platforms: macOS arm64, Linux x86_64 and Linux aarch64. (S10)
- T2, portable C99 source of the same runner (`--c99`). The same plan
  gives the same bytes. (S10)
- T3, the proof file and public statement of each run (section 8).

Chosen by the owner on 2026-12-21:

- Exports (S11): Ninja manifest, POSIX Makefile, compile_commands.json
  with a JSON graph, and Nix derivations. Each export writes a header
  that lists the guarantees it cannot keep. Ninja keeps explicit inputs
  and outputs, pools for k and restat for cutoff, but uses file times.
  Make uses file times and has no content cutoff or deduplication. Nix
  keeps content identity by store paths and uses its own sandbox. The
  compilation database lists only actions with the `compile`
  observation. An export refuses a plan that it cannot express
  (`EXPORT_UNSUPPORTED`). It never writes a weaker build silently.
- WASI WebAssembly (S13): the runner as wasm32-wasi, and WASI tools as
  sandboxed actions with capability-based file access (DECIDE-7).
- Remote Execution API v2 (S14): a client and a worker with the content
  store, the action cache and execution, and a mapping between Kiln keys
  and remote action digests (DECIDE-8).
- Solo5 unikernel (S15): Solo5 has no processes. The unikernel serves
  as the content store, action cache and coordinator for remote workers,
  and runs Kiln-native actions only. Solo5 does not run on macOS, so
  the gate needs a Linux machine; `--sim` runs locally (DECIDE-9).

## 8. Execution proofs (R10)

- Statement: for a public plan hash, a commitment to the source
  snapshot (a Merkle root over source digests), the tool digests and k,
  the run gave the output commitment D and the outcome table O by the
  Kiln semantics. The keys are correct, each hit is in the committed
  cache state, each miss ran in a valid schedule, and each recorded
  output is bound to its key.
- Scope (DECIDE-5): the proof covers the Kiln steps. Tool processes are
  outside it. Their outputs enter as witness values that digests bind.
  The proof does not show that a compiler made a correct object.
  Kiln-native actions are inside the proof, and WASI tools can be
  inside it later.
- System: a hash-based STARK. An AIR over a 64-bit prime field with an
  extension (Goldilocks by default, DECIDE-6), LogUp for memory and
  lookups, FRI with zero-knowledge masking (WHIR or STIR only after a
  measurement), Merkle commitments and a Fiat-Shamir transcript on
  SHA3-256. The goal needs a BCS argument in the quantum random
  oracle model. There is no lattice, pairing or discrete-log
  assumption.
- [S8](PROOF.md) checks only the polynomial component. Use the
  quadratic extension with u^2 = 7. Blind the base polynomial on
  its subgroup and mask the batch with an independent extension
  polynomial. The verifier checks an expected root, the claimed
  value at 1 and sampled folds. See [the source review](PROOF-SOURCES.md)
  for the exact transform assumptions. The oracle argument does
  not cover the complete transcript. The 128-bit target is open.
  See [S9](AIR.md) for a different protocol over the same field.
- S9 checks a complete successful traversal with at most 2048 rows,
  eight distinct sources and eight eligible cache entries. The
  verifier derives the layout and multiplicities. It authenticates
  main and shifted rows and checks the quotient and fold equations.
  A checked `prove` declaration supplies a circuit. The host must
  supply the witness and an independently selected statement.
  Use a separate main root for verification. The host checks the
  actual starts, files, repeats, eligible inventory and publication.
  See [the assumptions](AIR-SOURCES.md) and [test cases](AIR-TESTS.md).
- Hidden: file contents, arguments marked secret and cache contents.
  The S9 profile treats all literal arguments and environment values
  as secret. It shows their lengths, the plan with holes, public
  commitments, tool digests, k, mode, force and repeat flags,
  counts, decisions and discovery masks. It does not transmit the
  private visit word. The dimensions depend on the plan. The
  [work comparison](AIR-TESTS.md) also fixes the public options
  and outcome table. The full hiding argument is open.
- File digests are witness values in the statement by default. A mode
  proves SHA3-256 of files up to 135 bytes each inside the S9 AIR.
- Each hit in a [session proof](SESSION.md#links) refers to a session
  that ran the same action and got the same outputs. A later build can
  write the cache entry again while the link still names that session.
  With `--record DIR` the verifier reads the record of that session in
  DIR, and it writes a record of each session that it accepts.
  S12 compares the cost of recursive aggregation with one session
  proof per run with links by commitment.
- `langc verify PROOF STATEMENT` is C99. With `--record DIR` the same
  check is the MCP tool `verify` of `langc --record DIR mcp`, and the HTTP
  route `POST /v1/verify` of `langc --record DIR serve PORT`.
  Aggregation is not built.

## 9. Modules and imports (R7)

Four forms, before all other items:

- `import "path/file.kiln"` imports all definitions of a file.
- `import "path/file.kiln" (a, b)` imports a selection.
- `import Module` imports a module from the store by name.
- `import #HASH as name` pins one exact definition.

A path is relative to the importing file. A selection brings only the
named definitions. Their helpers stay available under their hashes.
Refusals: `IMPORT_ORDER`, `IMPORT_AMBIGUOUS`, `IMPORT_CYCLE`,
`IMPORT_MISSING`. The prelude `std` gives Root, Loc, Digest, Tool, Cmd,
Rule and typed rules for C and archives.

## 10. Codebase store and updates (R11, R12)

[The S4 guide](STORE.md) gives the checked fragment, hash bytes,
query rows, limits and rules for reuse and rollback.

- One portable file: a SQLite database `kiln.db`. Tables: definitions
  (hash, canonical typed term, type hash, dependencies), names (name,
  module, hash), history, obligations (tests, contracts, laws) and
  results.
- The hash is SHA3-256 of the canonical resolved form. Dependencies
  enter by hash, so the definitions form a Merkle DAG. Names are
  metadata rows. A rename changes one row. Callers refer by hash, so the
  cost does not grow with the number of callers.
- Text is input: `langc add FILE` and `langc update FILE` read text.
  `langc export DIR` writes text views. `langc fmt` gives one canonical
  text.
- An update is one transaction. Parse, resolve, then check only the
  definitions with a new hash. A known hash reuses its stored typing. A
  changed body with an unchanged type keeps a caller's typing if
  that typing depends only on the type. Check a conversion again if
  it used the value. Compute the set by reverse dependencies. Run each affected
  test, contract and law, then commit all tables or roll back all. The
  JSON result lists each obligation.
- `contract NAME : TYPE := TERM` states a precondition and a
  postcondition on a rule or function. It is checked as a law or as a
  bounded test.
- Queries: `name`, `hash`, `refs`, `callers`, `type`, `dependents`,
  `find-by-signature`, `history`, `affected`, and for builds `plan`,
  `why` and `impact`.
- A refusal is one JSON object: `code`, `def`, `line`, `col`,
  `message`, `hint`, and for build refusals the rules and locations
  involved (for `CYCLE`, the cycle).

## 11. Agent surface (R13)

- One canonical form per operation. `langc fmt FILE` prints it and
  `langc fmt --check FILE` gives `FMT_DIFF` and exit 1 on a difference.
- `langc check --json FILE` writes one `kiln-check-v1` line: `ok`,
  `counts` (`parsed`, `typed`, `laws_discharged`), `entries` and
  `diagnostics` with fix hints.
- SKILL.md with five graded examples: g1 one rule; g2 a C library with
  discovered headers; g3 an edit, then `dry-run` and `explain`; g4 a
  diamond graph with k = 2 and a duplicate rule; g5 a law about a plan
  and the proof of a run.
- `langc --record DIR mcp`, in C99 built by TinyCC, serves tools on
  stdio. S12 has the tool `verify`. S17 adds `check`, `check_json`,
  `fmt`, the queries, `plan`, `dry_run` and `explain`. The tools of S17
  are not built. `langc --record DIR serve PORT` gives the check of
  `verify` by HTTP on 127.0.0.1.
- AGENTS.md, and a README table that says when to use Kiln.
- `docs/TOKENS.md` compares token counts for the same builds in Kiln,
  Python and Rust, with a Makefile as a baseline and one fixed
  tokenizer.
- Discovery: an entry in the public MCP registries, an OpenAPI
  description of the HTTP tools and the price in the 402 response.

## 12. Funding and payment (R14)

- FUNDING.yml (from the owner's account defaults), funding.json,
  llms.txt and `.well-known/ai-donate.json` on a site.
- Paid tools with x402, from 0.01 to 0.20 US dollars for each call:
  `verify` a Kiln proof, `explain` a Makefile (convert it to a Kiln plan
  and report undeclared inputs), `check` a Kiln plan. `prove` a run
  costs more.
- AgentFund milestones: S9 (proof of a run), S11 (exports) and S14
  (remote execution).
- Human channels stay first: GitHub Sponsors. Measure calls and
  payments before a campaign.
- Each outward step needs an owner go.

## 13. Open decisions

The defaults apply until the owner answers.

| Item | Question | Default |
| --- | --- | --- |
| NAME | Name of the language | kiln-lang, `.kiln` |
| DECIDE-1 | Reading of "only type formers" | Data types come only from `quot`. Pi, Path, PathP, Glue, universes and truncation are kernel formers. |
| DECIDE-2 | Tw(2) | Defined in S3. A primitive is a proposal for S16. |
| DECIDE-3 | Content hash | SHA3-256. BLAKE3 is the faster option. |
| DECIDE-4 | Hermetic enforcement | A staged input directory on all hosts. Add Landlock or namespaces on Linux. On macOS, A1 stays an assumption. |
| DECIDE-5 | Proof scope | Kiln steps, with tool outputs as witness values. |
| DECIDE-6 | Proof field, hash and level | Goldilocks with a quadratic extension, FRI, SHA3-256 Merkle, 128-bit classical target stated in QROM terms. |
| DECIDE-7 | WASI build path | C99 output and a pinned external WASI toolchain first. An own wasm emitter later. |
| DECIDE-8 | Remote execution transport | Own HTTP/2 and protobuf code in C99. TLS from a local terminator. |
| DECIDE-9 | Solo5 gate | A Linux machine for the gate. `--sim` locally. Cache and coordinator role only. |
| DECIDE-10 | Export policy | ANSWERED: refuse what an export cannot express. The owner chose this on 2026-12-21 (section 7) and confirmed it on 2026-12-23. |
| DECIDE-11 | Determinism | Declared for each tool, with an optional second run. |
| DECIDE-12 | Failure caching | Do not cache failures. |
| DECIDE-13 | Payment rail, prices, AgentFund | No default. Owner go needed. |

## 14. Risks

- K1: the cubical model and canonicity of the full kernel are open.
- Hermeticity on macOS has no kernel sandbox, so B7 and B8 rest on A1.
- Proof cost grows with the number of actions and with digests proved
  inside the AIR. S12 measures rows, bytes, time and memory.
- The Remote Execution API needs HTTP/2 and protobuf. S14 can split.
- Exports lose guarantees. The header and `EXPORT_UNSUPPORTED` keep the
  loss visible.
- Self-hosting: S7 replaces the Makefile of this repository only when
  the Kiln build gives the same output bytes.
