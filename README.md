# kiln-lang

Kiln is a language design for builds. It is to replace Makefiles. A
Kiln program declares rules with typed inputs and outputs. The goal is
a checker that refuses each build that could fail at run time, and a
runner that uses content hashes, a bounded worker count, deduplication,
a dry run and an explanation of each rebuild. Each run should have a
zero-knowledge proof with post-quantum security and no lattice
assumption.

**S7 runs up to eight actions at once.** Declare
tools, rules and targets. The checker finds cycles, conflicting
writers and missing producers. The runner stages inputs, runs a
verified tool image and checks all outputs before publication.
Ask for a dry run, a reason tree or the rules a change can reach.
The checked target sets the worker count. The runner selects the
lowest ready rank, then the first slot. Two names for one action
share the result. Kiln can build its own compiler with TinyCC.

**S8 checks a masked polynomial commitment.** The C99
[proof components](docs/PROOF.md) take a row count, a context and
a public value at 1. A separate verifier checks the expected root,
the transcript and the opened pairs. Try `make proof-test TCC=tcc`.
The [security analysis](docs/PROOF-SOURCES.md) leaves the quantum
random oracle argument and the 128-bit target open.

**S9 checks bounded proofs of Kiln steps.** A
[checked declaration](test/s9/Diamond.kiln) selects a graph. The
[prover and verifier](docs/AIR.md) check action keys, cache
decisions, a legal order and the binding of outputs to keys.
Tools supply the results. The host supplies the eligible cache
snapshot. The experiment uses masked traces. The
[full hiding and security arguments](docs/AIR-SOURCES.md) are open.

**S10 adds native runners.** A native runner is one executable for
one checked target. `langc build FILE TARGET -o OUT` checks FILE,
writes C99 source for the plan and compiles it with TinyCC. With
`--c99` the result is the source and no compiler starts. The
[native guide](docs/NATIVE.md) gives the replies, limits and tests.
Native runs exist only on macOS arm64 with TinyCC. There is no
Linux run. On 2026-12-23 the full gate `s10-check` and the sweep
`s10-sweep` passed on macOS arm64 with TinyCC. S10 has no release.

**S11 adds exports.** `langc build FILE TARGET -o OUT` with `--ninja`,
`--make`, `--nix`, `--graph` or `--compdb` writes a checked plan in the
format of a different tool. It starts no action. The export lists the
guarantees that the format loses. For `--compdb`, Kiln writes this list
in a second file, `OUT.graph.json`, replacing any previous graph there.
If a format cannot express a plan, the
reply is `EXPORT_UNSUPPORTED` and no file is written. The
[export guide](docs/EXPORT.md) gives the contract, the refusals and the
tests. The runs in real tools exist only on macOS arm64.

Store checked Kiln code in one SQLite file. Import a file, a selection,
a stored module or one pinned hash. Preview the tests, contracts,
laws and circuits that a change reaches. If a check fails, the database keeps its
previous state.

The [syntax guide](docs/SYNTAX.md) gives the grammar and layout.
The [kernel guide](docs/KERNEL.md) covers universes, Pi, local
definitions, the Dedekind interval, Path, PathP, transport and
homogeneous composition. See [F1](docs/F1.md) for finite quotients
and [the store guide](docs/STORE.md) for commands and hash identity.
The [build guide](docs/BUILD.md) gives the syntax, model, limits,
sources and hypotheses of B1 through B7. The [file build guide](docs/RUN.md)
covers commands, effect types, recovery and the scope of B8 through B16.
See [workers](docs/WORKERS.md) for scheduling, events, the memory
bound and the checked compiler target.

## When to use Kiln

| Task | Fit for the planned language |
| --- | --- |
| Build with explicit inputs and outputs and no hidden dependencies | Yes. The checker refuses undeclared reads and writes. |
| Rebuild only what changed, by content and not by file time | Yes. Keys are hashes of commands, tools and inputs. |
| Run independent steps in parallel with a fixed limit | Yes. The worker count is part of the type. |
| Ask why a step reruns, or what a change reaches | Yes. `explain` and `impact` give typed reasons. |
| See a plan before running it | Yes. `dry-run` spawns and writes nothing. |
| Prove a law about a build graph | Yes. Laws are kernel paths. |
| Give a third party a proof that a build ran by its plan | [Session proofs](docs/SESSION.md#state-of-the-code) can include cache hits. The verifier can accept them with `--record DIR` if DIR has a record of each linked session. Hiding remains a goal. |
| Keep an existing Ninja, Make, Nix or IDE flow | Yes, by export. Each export lists the guarantees it drops. |
| Prove that a compiler produced a correct object | No. Tool processes are outside the proof. |
| Write a general script or service | No. Use a general language. |
| Use a proof system based on lattices, pairings or discrete logs | No. |

## Build and try S10

Use TinyCC and the SQLite 3 header and library. Run these commands
from the repository root.

```text
make -B check TCC=tcc S6_WORK=DIR
build/langc --version
build/langc fmt test/s1/imports.kiln
build/langc fmt --check test/s1/canonical.kiln
build/langc check --json test/s2/family.kiln
build/langc check --json test/s2/prefix.kiln
build/langc check --json test/s3/contexts.kiln
build/langc check --json test/s3/trace.kiln
build/langc check --json test/s3/dependency.kiln
build/langc check --json test/s5/diamond.kiln
build/langc plan test/s5/diamond.kiln all
build/langc check --json test/s5/cycle.kiln
build/langc check --json test/s9/Diamond.kiln
build/langc check --json test/s6/Reuse.kiln
build/langc check --json test/s6/Arms.kiln
build/langc check --json test/s7/Workers.kiln
build/langc check --memory test/s5/diamond.kiln all
build/langc --root build dry-run test/s5/empty.kiln noneNeeded
build/langc --root build impact test/s5/diamond.kiln all source/src/comment.c
build/langc build test/s5/diamond.kiln all -o build/diamond.c --c99
build/langc build test/s5/diamond.kiln all -o build/diamond-runner
build/diamond-runner --root build impact source/src/comment.c
build/langc build test/s5/diamond.kiln all -o build/diamond.json --graph
```

Require `s0 gate: ok`, `s1 gate: ok`, `s2 gate: ok`, `s3 gate: ok`,
`s3 matrix: ok`, `s4 gate: ok`, `s5 gate: ok`, `s6 gate: ok`,
`s7 gate: ok`, `s8 gate: ok`, `s9 gate: ok`, `s10 gate: ok` and
`s11 gate: ok`. Use an existing private directory for DIR. Both file sweeps run thousands of
child processes. `make check` does not run the S10 sweep. For that
sweep use `make s10-sweep TCC=tcc S6_WORK=DIR`. It takes more than
40 minutes.
The S0 version test
still requires `kiln-lang 0.0.0 (S0 stub)`.

`fmt` writes to standard output. `fmt --check` gives `FMT_DIFF` and
exit 1 if the text would change. The family file checks eight items
and discharges four laws. The prefix file gives `PATH_BOUNDARY` at
line 4, column 28 and exits 1. Of five parsed items, three checked
and one law passed before the fault.

In [this example](test/s2/readme.kiln), `rise` goes from 0 to 1.
The law checks its value at 1.

```text
def rise : Path I 0 1 := line (i : I) => i
law value : Path I (at rise 1) 1 := refl
```

In [this example](test/s3/first-class.kiln) a function takes a
presentation and gives its quotient. The first non-unit message
determines the image of the history.

```text
def El : Presentation -> Type := fun (p : Presentation) => quot p
def M : Monoid := monoid 3 0 2 {0, 1, 2, 1, 1, 1, 2, 2, 2}
def P : Presentation := present (cell {send : Fin 2 := gen {1, 2}}) by M
def Messages : Type := El P
def sent : Messages := push send 1 (nilCell Messages)
law image : Path (carrier M) (fold sent) 2 := refl
```

The [contexts](test/s3/contexts.kiln) check both actions of Tw(M)
and the order of composition in seven laws. The
[RuleSet laws](test/s3/rules.kiln) check idempotence and commutation
for variable keys. The [trace file](test/s3/trace.kiln) checks 19
items and six laws. The independent actions commute. A finish
affects a later start only for a declared input. The
[dependency file](test/s3/dependency.kiln) changes that order.
It exits 1 with `PATH_BOUNDARY` at line 9, column 1 after seven
items and one law. The false law and the following law do not count.

## Read a plan

The [diamond](test/s5/diamond.kiln) imports four
[rules](test/s5/Model.kiln). Its target allows four rule slots and
two workers. It requests two workers.

```text
import "Model.kiln"
target all : Graph 4 2 := graph 2 (cons a (cons b (cons c (cons d nil))))
```

The check accepts 12 items, including two laws and one test. The
[plan](test/s5/diamond.plan) groups a, then b and c together, then d.
The batches are `[[0],[1,2],[3]]`. Two names for one action share
one [key and result](test/s5/alias.plan). A [cycle](test/s5/cycle.kiln)
exits 1 with `CYCLE` at line 5, column 27. The hint gives the loop
and both locations. Four items, one law and one test passed first.

See [B1 through B7](test/s5/Laws.kiln), the [worker law](test/s5/capacity.kiln)
and the [whole-store argument](test/s5/Determinacy.kiln). A1 restricts
reads. To compare successful schedules, hold the source snapshot and
action results fixed. Independent executions also need repeatability.
The [model tests](test/model.c) compare all dependency graphs with
up to four keys at one, two and three workers. No test of a small
graph discharges a general law.

## Build a file

Use a private directory DIR. The example [model](test/s5/Model.kiln)
uses a sample digest. In a copy of that file set h to the lower
case SHA3-256 of the executable at `DIR/bin/tools/cc`. Put the
[diamond](test/s5/diamond.kiln) next to the copy. Supply source
files `DIR/source/src/seed.c` and `DIR/source/src/comment.c`. The
example tool takes the input paths in order and the output path
last. The [CLI test](test/cli.c) prepares this setup with a
[small test tool](test/tool.c). Use `make cli-test TCC=tcc` to
run the example checks without a manual setup.

```text
build/langc --root DIR dry-run diamond.kiln all
build/langc --root DIR explain diamond.kiln all output/obj/app
build/langc --root DIR build --check-det --events diamond.kiln all
build/langc --root DIR build diamond.kiln all
```

The first dry run puts `a` in `will-run` and the other three
actions in `may-run`. The first build repeats each miss to compare
outputs. With complete state and repeatable tools the second build
starts nothing. Missing outputs can be restored from
`DIR/output/.kiln`. A change to the comment file reaches b and d.
If b gives the same object, d can still hit.

By default a failure stops new work. Use `--keep-going` to finish
independent work. Put it before `--events`. The event list separates
visits, child ownership, starts, exits and publication. SIGINT stops
admission, ends the process groups and gives exit 130. A new build
recovers the journal before taking its snapshot.

Trust the workspace and the tool. On macOS, staged inputs do not
enforce A1. A tool can still read other files. The repeat check
samples A2. It cannot prove determinism. The [law table](docs/RUN.md#laws-and-evidence)
includes counterexamples to the literal B12 and B13 statements.

## Build a native runner

Use the same files and DIR as in the section before. The runner
contains the plan. It takes no FILE, no TARGET and no `--db`.

```text
build/langc build diamond.kiln all -o build/diamond-runner
build/diamond-runner --root DIR dry-run
build/diamond-runner --root DIR explain output/obj/app
build/diamond-runner --root DIR build --check-det --events
build/langc build diamond.kiln all -o build/diamond.c --c99
```

`langc build` checks the whole file first. On a refusal it starts no
compiler and writes no OUT. It starts no action of the plan. The
default compiler name is `tcc`. Put `--tcc PATH` after OUT to use a
different TinyCC program. After a change to FILE make a new runner.

On an equal start tree a runner must give the reply, exit status, tree
and store of `langc --root DIR`. For a correct command line, the reply
for an unknown location is the one permitted difference. Each program
has its own usage text. `make pair-test TCC=tcc S6_WORK=DIR` compares
the two. Some cases have [no test yet](docs/NATIVE.md#8-tests).

## Check the steps of a build

The [diamond circuit](test/s9/Diamond.kiln) checks seven items,
one law and one test. It adds 2048 to `circuit_rows`. Checking it
starts no tool. For a live example run `make air-live TCC=tcc S6_WORK=DIR`.
This test supplies the tool digest, makes a prediction, runs the
tools and compares the result with a clean build. It then proves
the steps and gives a separate process just the public input,
the initial commitment and the proof. It also tests early cutoff,
all hits, a changed tool and different file contents.

Use `build/langc prove FILE NAME` with the
[private input stream](docs/AIR.md#local-streams). Use
`build/langc verify ROOT` with the public stream. Authenticate
the statement and ROOT separately. Digest mode takes file digests
as witnesses. Byte mode checks SHA3-256 for each file of up to
135 bytes. See [limits and tests](docs/AIR-TESTS.md). Keep
these streams private during experiments.

## Build the compiler with Kiln

Run `make -B self-test TCC=tcc S6_WORK=DIR`. The test binds the
actual tool digest in a private copy of the [target](test/s7/Compiler.kiln).
It packs the Makefile sources, headers and an inventory of host
inputs. The checked action calls TinyCC once. The test compares every
byte with a fresh Makefile build and runs the separate executable.
It also checks a second build with no starts. Keep the Makefile as
the comparison and bootstrap path. See the [host assumptions](docs/WORKERS.md).

## Try a checked update

Start with a fresh database and a new export directory. Omit
`--db FILE` to use `kiln.db` in the current directory.

```text
build/langc --db build/demo.db add test/store/Base.kiln
build/langc --db build/demo.db add test/store/Use.kiln
build/langc --db build/demo.db query affected Base.flag
build/langc --db build/demo.db update test/store/off/Base.kiln
build/langc --db build/demo.db add test/store/Guard.kiln
build/langc --db build/demo.db update test/store/break/Base.kiln
build/langc --db build/demo.db query history Base.flag
build/langc --db build/demo.db rename Base.flag live
build/langc --db build/demo.db export build/views
```

[Use](test/store/Use.kiln) imports [Base](test/store/Base.kiln).
The preview lists two contracts, a test and a law. Changing the
flag to false keeps its type. Kiln reuses two caller typings and
checks all four obligations. [Guard](test/store/Guard.kiln) adds a
law that the flag must stay false.

The next update gives true. It exits 1 with `PATH_BOUNDARY` in
`Guard.preserved`. All five results appear in the
[reply](test/store/broken.expected). History still has just the
two accepted hashes. The rename changes one row. Export gives
checked text with the new name.

## Design and limits

Read the [request](docs/USER-ASK.md), [design](docs/DESIGN.md) and
[plan and gates](docs/PLAN.md). [AGENTS.md](AGENTS.md) gives the change
rules. The design is a draft. Open decisions are in design section 13.

Finite data comes from `quot`. Use `fold` to get a cell image.
Use `observe` to ask up to the monoid depth. For a
[class count](test/s3/counts.kiln) use `classes Q`. Ask for a
decimal bound with `digits (classes Q)`. A Word256 is a product of
32 bytes. Its count is 2^256. Explicit tables have at most 16
elements and the decimal result has at most 128 digits.

The current limit is eight rule slots and eight workers. A build
operation can take a string literal. There is no general string type.
S6 covers file and process effects, the content store, the action cache,
`dry-run`, `explain`, `impact` and B8 to B16. S7 covers the scheduler
and the first self-build. The S7 checks use a macOS host.
S8 tests masked FRI in C. S9 checks one bounded traversal.
S9 accepts replay under the same public input.
In S12, `build --session` can prove a run with cache hits. Each hit
links to a session that ran the action and got the same outputs.
The [session verifier](docs/SESSION.md#the-command-that-checks-a-session)
is `langc [--record DIR] verify PROOF STATEMENT`. With `--record DIR` it
can accept a statement with links if DIR has a record of each linked
session. DIR must exist. For one DIR, each run identifier has at most
one accepted reply. There is one exception. After a loss of power on
macOS a record can be gone, and then its identifier can be accepted
again. See the [state of the code](docs/SESSION.md#state-of-the-code).
Without `--record` the command refuses a statement with links, and it
cannot find a replay. The command `langc --record DIR mcp` serves the same
check as the tool `verify` of an [MCP server](docs/SESSION.md#mcp) on
stdio. The command `langc --record DIR serve PORT` serves it as the
[HTTP route](docs/SESSION.md#http) `POST /v1/verify` on 127.0.0.1, with no
TLS. The [run guide](docs/RUN.md#verify-a-session-by-http) shows a request.
S10 covers the native runner and its C99 source. The S10 checks use a
macOS arm64 host with TinyCC. Linux x86_64 and Linux aarch64 are
[not tested](docs/NATIVE.md#9-platforms-and-open-linux-evidence).
S11 covers the five exports. An export is not a proof that the other tool
keeps the Kiln laws.

[Tw(2)](test/s3/tw2.kiln) uses the Dedekind interval. Glue,
univalence, local truncation and the primitive Tw(2) question wait
for S16. A full kernel model and canonicity remain open.

## Licence and funding

Choose [MIT](LICENSE-MIT) or [Apache-2.0](LICENSE-APACHE).

This work is open infrastructure for agents that need verifiable correctness. Sponsor it at https://github.com/sponsors/MavenRain.
