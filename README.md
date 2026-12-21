# kiln-lang

Kiln is a language design for builds. It is to replace Makefiles. A
Kiln program declares rules with typed inputs and outputs. The goal is
a checker that refuses each build that could fail at run time, and a
runner that uses content hashes, a bounded worker count, deduplication,
a dry run and an explanation of each rebuild. Each run should have a
zero-knowledge proof with post-quantum security and no lattice
assumption.

**S0 is a seed.** TinyCC builds a `langc` stub. The stub prints its
version, accepts an empty file and refuses each definition with
`NOT_YET`. There is no parser, checker or runner yet.

## When to use Kiln

| Task | Fit for the planned language |
| --- | --- |
| Build with explicit inputs and outputs and no hidden dependencies | Yes. The checker refuses undeclared reads and writes. |
| Rebuild only what changed, by content and not by file time | Yes. Keys are hashes of commands, tools and inputs. |
| Run independent steps in parallel with a fixed limit | Yes. The worker count is part of the type. |
| Ask why a step reruns, or what a change reaches | Yes. `explain` and `impact` give typed reasons. |
| See a plan before running it | Yes. `dry-run` spawns and writes nothing. |
| Prove a law about a build graph | Yes. Laws are kernel paths. |
| Give a third party a proof that a build ran by its plan | Yes. The proof hides file contents. |
| Keep an existing Ninja, Make, Nix or IDE flow | Yes, by export. Each export lists the guarantees it drops. |
| Prove that a compiler produced a correct object | No. Tool processes are outside the proof. |
| Write a general script or service | No. Use a general language. |
| Use a proof system based on lattices, pairings or discrete logs | No. |

## Build and try S0

Run these commands from the repository root with TinyCC on the search
path.

```text
make check TCC=tcc
build/langc --version
```

The gate prints `s0 gate: ok`. The version line is
`kiln-lang 0.0.0 (S0 stub)`.

## Design and limits

Read the [request](docs/USER-ASK.md), [design](docs/DESIGN.md) and
[plan and gates](docs/PLAN.md). [AGENTS.md](AGENTS.md) gives the change
rules. The design is a draft. Open decisions are in design section 13.

## Licence and funding

Choose [MIT](LICENSE-MIT) or [Apache-2.0](LICENSE-APACHE).

This work is open infrastructure for agents that need verifiable correctness. Sponsor it at https://github.com/sponsors/MavenRain.
