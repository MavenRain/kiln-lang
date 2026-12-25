# Checked workers (S7)

## Commands

```text
langc [--db DB] check --memory FILE TARGET
langc [--db DB] --root DIR build [--force] [--check-det] [--keep-going] [--events] FILE TARGET
```

Give flags once, in this order. Omit --keep-going for stop. There is
no worker override. The target gives the actual count k and its cap.
Require 1 <= k <= cap <= 8, even for an empty graph. Check the whole
file before using the target. Keep the [check](KERNEL.md) reply and
first error for a refusal. Keep the existing usage lines and exit 2
for bad arguments. A memory query has no root and does no file work
on the graph. A plan still gives static batches. Use [dry-run](RUN.md)
on the same initial state for either policy. No query starts a child
or changes state.

Keep the kiln-build-v1 fields and order. Use the same status, process
and error cases as in [file builds](RUN.md). An unused representative
has status Blocked, no starts and no result. The slots table resolves
each alias to its first slot. Only that representative has a step.
Each alias gets that same complete output vector. A global tree
binding or journal error keeps the original fault on each step.
In that case record one block per representative and no visits.

## Order and ownership

One coordinator holds the writer lock from recovery through cleanup.
It is the only writer of content and indexes. Recover once before the
snapshot. Settle all known hits and misses before any repair. A shared
missing blob gives two misses even if the first action replaces it.
A pending lookup waits for actual producer results. Never use a prior
projection as evidence of producer success. Keep equal-digest cutoff.
Use the [key fields and journal](RUN.md#keys) unchanged.

A waiting representative becomes ready when all its direct producers
have succeeded in this attempt. From the ready set take the least
(rank, first slot) and the lowest free lane. Recompute after each
decision. A hit verifies or restores its files in that lane without a
process. A miss takes the same lane through checks, an optional second
sample and publication. Keep stage i for the first process and i + 8
for the repeat. A lane owns at most one live leader and its group.
The repeat gets a new stage, deadline and streams. It is part of the
same decision. Compare both the output digests and discovery set. A
match is a sample only.

Observe process results as they become available. Process all results
in one observation in (rank, first slot) order before filling vacancies.
Earlier observations take precedence. There is no rank barrier. A
completed result releases its consumers as soon as all their inputs
are ready. Verification, cleanup and the journal commit must succeed
before the lane can supply outputs. A failure supplies none. Prior
complete results stay eligible under their original keys.

Each child has two nonblocking data pipes and a close-on-exec
status pipe. Use the monotonic clock from process setup. Service
the pipes together. At each pass take at most one part per stream,
check the caps, look for exits and then check the individual deadlines.
After SIGINT check the deadline before the exit.
Use at most 10 ms per poll and shorten it for an earlier deadline.
Service children between 16384-byte hash or copy blocks and on
tree visits. A blocking host call can delay observation. This
interface gives no hard real-time guarantee. An exit collected
while another action publishes has priority over a new admission.

The first observed failure gives the build status and exit 1. Mark
its dependents blocked. With stop admit no more actions. Drain each
active action, including its checks, and report its own outcome.
With --keep-going continue with independent work. With SIGINT stop
admission and repeats. Signal all active groups with SIGTERM. Allow
up to 100 ms of grace, send SIGKILL to survivors, drain and close
the pipes, reap leaders and clean stages. Stop group members before
reaping each leader. Keep a committed action. Undo an incomplete
publication or leave the recoverable intent if rollback fails.
SIGINT takes precedence over a failure and gives Interrupted and exit
130. A process kill can leave a journal for the next writer. Neither
test models power loss.

Install the interrupt handler before reading a file command.
Finish checking the source. A valid build interrupted before the
tree opens gives an interrupted reply with no visits. Check again
after setting up the pipes before fork. An interrupt can also catch
the child between fork and exec. A child that stops in setup must
report that fact on the status pipe. Record own and exit with no
start. On exit reserve the leader
with a non-reaping wait, stop helpers even if they kept a stream
open, then drain the pipes and reap. Keep the status of a leader
that responded during grace. A stopped action cannot supply a
producer result. A journal already committed still supplies one.

## Events

With --events append peak, child_peak, visits and events after steps.
Report peaks in lanes and owned child leaders. List coordinator events
in observation order. Each event is an array of kind, representative,
lane, attempt, busy lane mask and owned lane mask after that event.
Use zero based indices. Use null for the lane of a blocked key.
Attempt 0 is a logical event, 1 the first process and 2 the repeat.

| Kind | Meaning |
| --- | --- |
| begin | Reserve a free lane for one decision. |
| own | Fork returned a leader. |
| start | The runner observed exec through the status pipe or streams. |
| exit | The leader has been reaped and the pipes closed. |
| ok | Complete the result and release the lane. |
| fail | Close a failed or interrupted visit and release the lane. |
| block | No visit. A failed dependency or a stop prevented it. |

Allow at most 8 events per key and 64 in all. A pre-exec error can
have own and exit without start. An allocation error can fail before
own. Count starts only from start. Record a representative once in
executed even on two starts. visits gives +i at begin and -i only on
success. At most 16 logical events fit. On success check the complete
word as a Run. Its Trace records only the finishes that matter to each
start. A failed prefix cannot stand for a complete Run. The S5 model
takes a supplied word and explicit outcomes. It launches no worker.
The fixed S6 test batches remain separate from the public policy.

## Static memory

On success check --memory prints one kiln-memory-v1 line with target,
slots (the rule cap), worker_cap, workers, fixed, stack, per_worker
and bytes. Numbers after workers are bytes. Reserve 2097152 for fixed
state, 8388608 for the coordinator stack and 393216 per requested
worker. The total is 10485760 + 393216 * k. Check the range and the
multiplication and sum before allocation. Use one thread and one
bounded array of k workers. Even the empty graph has a positive k.
The largest total is 13631488 bytes. A ninth worker is outside the
type. A type or request over its bound gives CAP_EXCEEDED.

Fixed state covers the request, graph, edges, queue masks, lane
assignments, action records, stream results, histories, event log,
prediction, explanations and reply state. A lane holds two jobs with
two bounded streams each and a separate repeat record. Charge local
command, copy, hash, package, journal and cleanup buffers to the stack.
Keep checks of layout, allocation and measured use in the C gate.
Count the runner after checking. Compiler arenas, SQLite, the C library
and loader, kernel file and pipe buffers, the process image after fork
and tools have separate owners. The bound is for runner storage. It
does not give a limit on tool memory or total system residency.

### Storage calculation

The two compile-time checks in [the runner](../src/runner.c) bind
the following storage to the fixed and per-worker limits. No
allocation depends on the size of an output file or the duration
of a tool.

| Charge | Objects and bounds |
| --- | --- |
| Fixed | One LiveRun, PlanRequest, BuildTree, Invocation and Coordinator. Include eight checked rules, first slots, ranks, dependencies, masks for waiting and ownership, eight LiveStep results, the visit word, Run and 64 event records. |
| Per worker | One Worker with two ActionJob values, one sample ActionRecord and two indices. Each job has one Proc and one SourcePack. Reserve both stages even without the repeat flag. |
| Streams | One ProcResult per step and per job. Each result has two counts, two arrays of 65535 bytes, a tag and a detail. Bound active pipes by 3 * k. |
| Stack | One coordinator stack. There is no worker thread. The stack charge includes the temporary graph check, at most 24 poll entries, 16 argument paths, eight bindings, host paths, hash states, transfer blocks, manifest, response file, journal and validation and cleanup frames. |

The stack allowance assumes an 8 MiB main stack and the TinyCC
host ABI. File recursion decreases a depth of 32. Graph walks
use at most eight slots. A directory frame has a 512-byte path
or a name and fixed state. The large buffers occur outside these
recursive frames. Recovery uses one scratch job. A transfer uses
a 16384-byte block. A record codec has 8192 bytes for data. A
manifest uses 1296 bytes and a response file uses at most 4352.
The runner streams the reply. It does not accumulate hex strings.
The native frame layout, allocator bookkeeping and library calls
depend on the host. Check the ABI when porting.

For base B, unit U and count N require U > 0 and
`N <= (SIZE_MAX - B) / U` before computing `B + N * U`.
Apply the check to the published bound and the layout. Allocate
only after checking the layout against the non-stack portion.
[The allocation test](../test/footprint.c) measures the two live
heap blocks where the allocator exposes their sizes. It charges
the other fixed objects and the full stack, checks the limit,
and reports stack samples and process peak residency separately.
It uses eight keys, 16 arguments, eight bindings, eight outputs,
both full streams and two samples, at k = 1 and k = 8.
[The worker test](../test/workers.c) checks exact fits and the
first excess for addition, multiplication, worker and graph caps.

## A response file for a compiler

Use `packArg l` with a source location. It counts as one of 16
arguments and one ordered read. Use at most one per command. A wrong
root gives BUILD_POINT. A second package gives CAP_EXCEEDED. Use
argument tag 4, the source role and path, and the digest of the whole
file. The file is one declared, bounded input. Its contents cannot
give access to another host file. Preserve the same input in plan,
impact, authority checks, readValues and stored programs.

Use the eight bytes KILNPK1 and LF. Then give 1 to 64 entries to
end of file. Each has a one-byte tag (1 for a compiler operand, 0
for a support file), a one-byte name length, a four-byte little
endian data length, the name and the data. Use flat ASCII names of
1 to 63 letters, digits, underscores, hyphens and periods. Start
with a letter or digit. Refuse case aliases and repeats. At least
one entry must have tag 1. Limit the whole file to 67108864 bytes.
Malformed data gives File with Io. A size excess gives File with
Over. Do not exec on either fault.

In the private working directory expand each file under src and
make kiln.rsp with one src/NAME and LF per operand in input order.
Use mode 0400. Pass @kiln.rsp. No entry can inject a flag, another
response file or a parent path. Include these files in stage checks.
Recheck names, digests, file modes, links and the exact set. A
changed input gives InputChanged. No change to the check for an
extra output, a missing output or a discovery record is permitted.
The 512 entry and 4096 cleanup limits still apply.

The self-build runs TinyCC directly. It uses a package of the ordered
C sources, headers and a host input manifest. Bind the actual tool
digest. Use -std=c99 -Wall -Werror, a separate langc output and
-lsqlite3. Compare all bytes with a fresh Makefile build. Verify
the manifest again. The manifest identifies the observed SDK and
library files. On macOS the compiler still reads host files. Assume
a stable tool installation, system libraries, loader and source tree.
This test cannot establish A1 or A2.

Run `make -B self-test TCC=tcc S6_WORK=DIR` with an existing
private directory. The [test](../test/self.c) first obtains a
verbose TinyCC input list outside the action. The S7 package had
34 C files and 12 headers. [S8](PROOF.md) used 38 C files and
14 headers. The ordered list added field, commit, fri and verify,
then proof.h and proof_internal.h in the header list.

[S9](AIR.md) adds the following C files, in order. Keep the
prefix `src/` for every response operand.

```text
air_plan.c air_rows.c air_constraints.c air_protocol.c air_verify.c
air_host.c air_trace.c air_prove.c
```

[S12](SESSION.md) puts src/runproof.c after this list, as the last C
file. It takes the place of air_cli.c. Append air.h and
air_internal.h to the headers. [S10](NATIVE.md)
removes package.h and puts native_text.h after runtime.h. The package
text is now in src/stage.c. The counts do not change. Keep all 47 C
files first, then 16 headers. Member 64 is host.inputs with the
observed host paths and SHA3-256 digests. The stage builds kiln.rsp
from the 47 operands. The package is at the 64 member cap. Bind the digest
of the copied TinyCC executable to the tool. Keep seven arguments,
an empty environment, one declared source and one output. The
action runs the compiler directly. The inventory is a separate
probe and gives no evidence that the OS enforced the read set.
For exact comparisons keep the order and spelling of the relative
source names and the output name `langc`. Use separate directories.
On the tested macOS host, absolute input names changed the Mach-O
string table. The output name entered the ad hoc signature.
The Linux file policy has no general SDK allowance. The macOS
comparison cannot establish that a Linux self-build will run.

Add and update the checked target. Export the module and check it
again in a new database. Build the exported target, then request
the original. The qualified spelling can change, but both must
have the same key. Compare the private result to the Makefile
binary before making a separate executable copy for testing.
Keep toolchain copies, manifests and host paths in the private tree.

## Evidence and limits

The [worker fixture](../test/s7/Workers.kiln) compares serial and
overlapping words. The [alias fixture](../test/s7/Policies.kiln)
checks the producer and alias sets. The [compiler fixture](../test/s7/Compiler.kiln)
checks the command, read authority and ordered input. Keep the S5
and S6 general paths and the [law qualifications](RUN.md#laws-and-evidence).

Use [the event audit](../test/observe.h) to reconstruct the lane of
each key and count the initial boundary and each transition. On
success compare the whole visit word, producer sets, busy masks,
store and output digests. For a failed prefix check only completed
records and actual partial events. Compare recovery with a clean
run on the same source and tool choices. The completed set may
differ between policies or interrupt points. None of these checks
discharges a general host law or gives a zero-knowledge proof.
