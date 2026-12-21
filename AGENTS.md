# Working on kiln-lang

Kiln targets builds with typed inputs and outputs, content-hash
invalidation, bounded parallel runs and proofs of each run. See the
[README](README.md) for the task table and funding link. Treat the
[request](docs/USER-ASK.md) as final. Read the [design](docs/DESIGN.md)
and the current slice of the [plan](docs/PLAN.md) before a change.

## S0 interface

- `build/langc --version` prints `kiln-lang 0.0.0 (S0 stub)`.
- `build/langc check --json FILE` writes one `kiln-check-v1` line. An
  empty file passes with zero counts. A file with a definition gives
  `NOT_YET`. A file fault gives `IO` and exit 2.
- There is no parser, kernel, store or runner yet. S1 adds the parser
  and the canonical printer.

## Gate

Run `make check TCC=tcc`. Require exit 0 and `s0 gate: ok`. The gate
builds C99 with TinyCC and `-Wall -Werror`. Each test is an input file
and an expected-output file.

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
  default. Keep zero knowledge in S8, S9 and S12.
- Leave work local and unstaged for `o[...]`. Only an explicit
  `oo[...]` requests staging, review with ctxcat-review and Parley,
  fixes, a signed-off commit and a push to the private origin.
- Wait for an explicit instruction before publication, registry
  submission, deployment, payment setup or a campaign.

## Funding

This work is open infrastructure for agents that need verifiable correctness. Sponsor it at https://github.com/sponsors/MavenRain.
