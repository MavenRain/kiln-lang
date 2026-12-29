# File builds (S6 and S7)

See the [worker contract](WORKERS.md) for order, events, memory and
the compiler target. See [BUILD.md](BUILD.md)
for the graph, the S5 key bytes and the pure reference. See
[DESIGN.md](DESIGN.md) sections 3, 5, 6, 13 and 14 for the laws,
choices and risks. A kernel check never starts a process.

## Commands

```text
langc [--db DB] --root DIR dry-run [--force] [--check-det] FILE TARGET
langc [--db DB] --root DIR build [--force] [--check-det] [--keep-going] [--events] FILE TARGET
langc [--db DB] check --memory FILE TARGET
langc [--db DB] --root DIR explain [--force] FILE TARGET LOC
langc [--db DB] --root DIR impact FILE TARGET LOC
langc [--db DB] --root DIR perform FILE NAME
```

Check the whole file as for plan. Reject a bad target, a missing
effect or a later error before opening the build tree. Preserve the
check reply, exit and error line. A usage error exits 2. A checked
request gives one JSON line and empty standard error. A build that
fails exits 1. A received interrupt exits 130. Keep the process
streams separate from the CLI streams. A returned effect result,
including an error arm, is a successful observation.

DIR is a trusted workspace. Bind the source root x to source/x,
the output root x to output/x and the logical tool /p to bin/p.
Use the role prefix in LOC. Keep these trees separate. Reject links
in a path. On a case-insensitive volume reject two spellings of
one root or file in the same role. Reject an output that must also
be the parent of another output with NotDirectory. Check output
paths before launch. Reserve output/.kiln, including case variants, for
the runner. Require one volume with uniform name comparison and no
overlapping mounts. Use a single writer. Assume a stable source
and tool snapshot and no concurrent changes to the trees. Keep
the checked code database separate.

Use at most 640 bytes for the resolved workspace path. Keep relative
host paths below 512 bytes with at most 32 components. The logical
root and eight path components still have the tighter S5 limits.
Take a nonblocking lock on the existing workspace directory. Share
the lock for queries. Require an exclusive lock for a writer.

## One bounded effect

Use ordinary application. The first argument of each operation is
a closed Rule. It sets the access list. A value of Act A is a
checked request with result type A. Use the compact write
presentation of F1. Preserve the operation, rule and operands. Its
result index is a concrete finite quotient. The host interprets one
cell at a time. The fixed rule interpreter handles every result.
There is no guest recursion or arbitrary process callback.

| Term | Type inside Act |
| --- | --- |
| `read r l n` | `Capped FsErr (Bytes n)` |
| `fileDigest r l` | `Capped FsErr Digest` |
| `list r l n` | `Capped FsErr (List n FileName)` |
| `write r l b` | `Result FsErr Unit` |
| `remove r l` | `Result FsErr Unit` |
| `spawn r` | `ProcResult stdoutCap stderrCap` |

Result E A is Sum E A. Capped E A is Sum E (Option A). The three
cases are error, over and value. The read limit is 0 to 65535
bytes. Use Bytes 65535 for b. List 0 to 255 names in byte order,
excluding dot and double dot. A FileName has 1 to 255 bytes.
Return over on the first extra byte or entry. Stream SHA3-256 in
16384 byte blocks. Limit each tool, staged file and digest input to
67108864 bytes. This limit also applies to output content. The
value constructor remains `digest hex`.

A read, digest or list needs the exact location of a `readArg`,
`discoverArg` or `packArg` of r. A write or removal needs a
declared output. Reject READ_UNDECLARED and
WRITE_UNDECLARED at the operation. Apply the same checks at the
host boundary. Write a new file, close it and rename it. Never
truncate the destination in place. Use the six FsErr cases.

| Case | Condition |
| --- | --- |
| NotFound | No such path |
| NotPermitted | Denied access or read-only storage |
| NotDirectory | A parent or list operand is not a directory |
| NoSpace | Storage or quota exhausted |
| Io | Other file failure or unsupported file kind |
| OutsideRoot | Invalid path, link or reserved tree |

`perform` replays an interrupted publication under the writer lock
before interpreting the named checked request once. It never tests
an action key for reuse. A spawn here is a probe in a private
directory. Discard its files. Only build can publish a rule result.

## Process and discovery

Use the S5 limits. Verify the actual program bytes against the
declared digest before use. An updated tool needs an updated
declaration. Execute the bound path directly. Pass the ordered
literal, read, package and write arguments and exactly the declared
environment. Use a private copy of the logical working directory.
Make staged input copies read only. Give each action a private
output tree and scratch space. Give the child an empty stdin.

| ProcResult | Fields and rule result |
| --- | --- |
| Exit | Code and both byte streams. Require zero and exactly the declared outputs. |
| Signal | Number and both streams. Fail. |
| SpawnFault | FsErr. Fail. |
| Timeout | Both streams. Fail. |
| Over | Either stream exceeds its own cap. Fail. |

The time limit applies to an action that is still at work when the
runner looks at it. An action that has ended is not a timeout, also
if the runner looks after the limit. It then has at least 1 s for its
pipes to close. If a process outside the group holds a pipe open
after that time and after the limit, the result is Timeout.

Stop the process group on timeout, excess output or interrupt.
For SIGINT give each group up to 100 ms after SIGTERM before SIGKILL. On
exit or signal, stop remaining members before reaping the leader.
Close the pipes. Refuse an undeclared, linked, missing
or nonregular output after exit zero. Discard temporary files on
failure. With --check-det repeat a miss in a fresh stage and require
equal output and discovery records. Count the extra process. A
second sample cannot establish determinism.

The checked result constructors use the expected ProcResult bounds.
Use `exited code out err`, `signalled number out err`, `spawnFault e`,
`timedOut out err` and `outputOver`. Use `exitCode n` for ExitCode
from 0 to 255. Use `signalNo n` for SignalNo from 1 to 255. An
invalid numeral gives CAP_EXCEEDED. Keep both byte bounds on the
streams, including zero. For a result p use `procArm p` and
`procValue p`. The first selects the case. The second retains the
payload. For Streams equal to Prod (Bytes out) (Bytes err) it has
this type.

```text
Sum (Prod ExitCode Streams) (Sum (Prod SignalNo Streams) (Sum FsErr (Option Streams)))
```

Use the FsErr names in the table above and the five ProcArm names
Exited, Signalled, SpawnFault, TimedOut and OutputOver. These are
small ordered alphabets. A select needs an arm for every name in
that order. A missing arm gives SELECT_SIZE. The last two process
cases have some streams and none in that order. The result labels
can serve as witnesses for paths. They never run a process.

A1 restricts the tool to the staged inputs and its tool image. On
macOS this is an assumption. A2 requires the same result on equal
inputs, including the declared environment and the set discovered.
Assume stable system libraries and no external side effects. Require
helpers to keep the user's identity and stay in the process group.
A tool declaration proves neither A1 nor A2.

On Linux use [Landlock](https://docs.kernel.org/userspace-api/landlock.html)
with truncate control (ABI 3 or later). Require the rule set before
exec. Allow the staged trees, the program and system loader files.
The library trees and loader cache are part of the trusted host.
This file policy does not address network effects. The macOS gate
does not test the Linux branch.

Use work.0 through work.7 for the first attempts and work.8 through
work.15 for repeats. Under each directory put the input copies in
`in`, new outputs in `out` and the working directory in `wd`. Use relative
paths for file arguments. Check at most 512 entries in a stage and
reject unexpected entries. Limit cleanup to 4096 visits per work
directory. A tree outside the cleanup limits can require operator
action. Do not publish if cleanup fails.

`discoverArg l` declares a possible source and passes its staged
path in argument order. It shares the 16 argument bound. A missing
candidate has no staged file. With such arguments require the tool
to write kiln.deps in its working directory. Write zero or more
distinct root/path lines, each with LF. Accept at most 16 lines of
at most 80 bytes plus LF. Require each line to name an available
candidate. Record the set in argument order. A violation fails the
action. Do not publish the list as a user output.

## Keys

Reuse the [S5 record](BUILD.md#pure-reference-execution) exactly for
an ordinary rule. Replace the supplied tool digest by the verified
digest. Compare the two implementations in tests. Number fields use
four little-endian bytes. Text fields have a number of bytes then
those bytes. Encode a location as the source bit and path text.
Digest fields use lower case hex text. Preserve repeats and field
boundaries. Neither times, physical paths, names nor slot numbers
occur in these records. Always hash content, including in proof mode.

Use tag 4 for a source package. Count its digest once at its read
position. The [format](WORKERS.md#a-response-file-for-a-compiler)
binds the file names, tags, order and contents. For discovery use
tag 3 in the command. Use a second domain for
the pre-discovery record, kiln-snapshot-v2. Write the tool digest,
command digest, ordinary read count and digests, then the candidate
count and each location, availability bit and digest if available.
This conservative check can rerun a tool when an unused candidate
changes. It covers a change to an absent or unreported input that
can change the next set. For this snapshot use the last successful
discovery record. Hash kiln-action-v2, the snapshot digest, the
found count and each found location and digest. On success compute
the key with the actual set before insertion. Never use the first
guess as a successful key.

## State

Choose the lowest ready rank and then the first slot. Only a
verified success in this run, including a completed hit, can supply
a generated input. Compare actual input digests at the visit.
A changed key with equal
output digests stops invalidation on those edges. A volatile tool
and --force bypass reuse. Keep older valid keys. Store no failure.

Keep four indexes under output/.kiln. Each index has one file per
digest, with the lower case hex digest as its name.

| Directory | Map |
| --- | --- |
| content | Output digest to bytes |
| actions | Action key to reusable success |
| sets | Discovery snapshot to the 64 bytes of the successful key |
| last | Destination family to the last complete record for reasons |

Hash the text field kiln-destinations-v1, the count and each ordered
output location for the family. A last record alone cannot give a hit.
Verify the requested key, destinations and all content before reuse.
Restore missing or changed files on a hit. Verify the restored bytes.

Use a record of at most 8192 bytes, including a final 64 byte hex
SHA3-256 check of all preceding bytes. Use the same numeric and
string conventions as for keys. In the record store digests as
fixed 64 byte hex strings. Store these fields in order.

1. Version 1, reuse bit, changed and previously present output masks,
   environment, read and output counts, then candidate, available
   and found read masks. Bit zero denotes the first entry.
2. Key, snapshot, command, command without environment and tool digests.
3. Each environment name and value digest, then each read location
   with its digest if present.
4. Each output location and digest. For a previous file that must
   change, add its backup digest and mode. Clear the backup masks
   in the indexes.

Write verified content first. Save each changed old file as backup.i.
Write the intent and backups' digests in pending. Install each output
through a temporary file and rename. Check each digest. Rename pending
to committed only after the last check. This rename commits one
action. Finish the indexes, then remove committed. Replaying pending
restores the old files and removes new files. Replaying committed
finishes the indexes. Reject a damaged journal or a missing required
backup. Repeat recovery before the next writer uses the state.

Queries check the journal, ignore pending results and include a
committed result even before indexing. Physical files can differ
between an interrupt and recovery. Only the complete action record
can supply a result. Readers outside the lock have no guarantee of
a single view across files. The tests interrupt processes. They do
not simulate loss of power or storage.

## Queries

Use one snapshot for prediction. A missing mandatory input or an
unusable tool blocks its rule and its consumers. A producer that
may change leaves its consumer in may-run. Otherwise a reusable
success gives hit and a miss gives will-run. Dry queries create no
directories or files, write no state and start no actions.

Use the same snapshot rule on a real build. Settle all known lookups
before changing the cache. Two independent keys can refer to the same
missing content. Both miss on that snapshot. Restoring the content
for the first must not change the settled decision for the second.
Resolve a pending key only after its producers complete.

For explain follow the inputs of the producer. Show Hit and the key
or Miss and one reason. Where the next key depends on a producer,
show the dependency and wait for the actual result before asserting
an input change. Compare to the last complete record for the same
ordered destinations. Pick the first applicable reason.

| Priority | Evidence |
| --- | --- |
| Forced | Explicit force or volatile tool, with the tool path |
| NoEntry | No reusable record or missing or damaged content |
| ToolChanged | Logical tool path and old and new actual digests |
| CmdChanged | Old and new command digests without the environment |
| EnvChanged | First changed name and old and new value digests |
| SourceChanged | First changed direct source and both digests |
| DiscoveredChanged | Changed candidate, presence or discovery input and digests |
| UpstreamChanged | Changed producer, location and both digests |

A hit on an older complete key takes precedence over a difference
from the last record. On a miss with an earlier record, check the
field changes before reporting unusable content. impact starts at
the named location and follows producer to reader edges, including
possible sources. This is the right action of section 3.2. A path
of changes extends on the right in traversal order. It reports
reachability even when a later hit stops propagation.

## Reply formats

Use JSON arrays in first-slot order. A slot table lists each name and
its representative. The same representative supplies every alias.
Use these schemas and fields. See the exact replies in test/cli.c.

* kiln-dry-v1 has target, slots, hit, will-run, may-run, blocked and
  faults. Each fault gives the slot, rule result and file case or null.
* kiln-build-v1 has target, slots, status, starts, executed, hit and
  steps. Give the status, number of process starts, decision, key and
  outputs per representative. Give a key and outputs only on success.
  An output is a pair of location and digest. A process result belongs
  to the miss that ran. Count both starts of a repeat. A probe before
  exec or an unused slot has no start.
* kiln-explain-v1 has target, location and tree. Give slot, rule,
  decision and parents at each node. A decision is Hit with a key,
  Miss with a reason and its evidence, Pending with the direct parent
  slots or Blocked with its fault. Pending makes no claim that a
  producer will change its output. A missing digest is null.
* kiln-impact-v1 has target, location, slots and reachable. Start at
  direct readers, excluding the producer of the given output.
* kiln-act-v1 has name and result. Use Error with FsErr, Over with
  null, or Value with hex bytes, a digest, an array of hex names or
  null for Unit. For spawn use Exit or Signal with a triple of number
  and two hex streams, Timeout with both streams, SpawnFault with
  FsErr or Over with null. Return raw process observations for this
  probe even if a rule would refuse the outputs.
* kiln-host-v1 gives an error when opening the workspace fails.

Use Ok for success. Rule errors are Blocked, File, Tool, Exit,
Signal, SpawnFault, Timeout, Over, Interrupted, WRITE_UNDECLARED,
MISSING_OUTPUT, DISCOVERY_OUTSIDE, NONDETERMINISTIC, Cache and
InputChanged. A file fault carries its FsErr or Over. An unknown
effect gives ACT_NAME. For explain require a declared output. For
impact accept a declared output or input. A missing location gives
PLAN_LOC. Both refusals use position 0:0 after a full check.

Stop is the default. Finish active visits after the first failure.
With `--keep-going` also admit independent ready actions. Block
every dependent of a failed action. For the optional fields of
`kiln-build-v1` see [events](WORKERS.md#events). The S6 file tests
can supply a fixed list of same-rank batches within the target
bound. Check this order before launch. The CLI has no such option.

## Laws and evidence

Keep the statements of [design section 6](DESIGN.md) unchanged.

| Law | Statement | S6 and S7 evidence |
| --- | --- | --- |
| B8 | Under A1 and A2, a successful build gives the output digests of a clean build. | File comparisons under the host assumptions below |
| B9 | An action runs only when its key misses. | General path for eligible lookup, with a separate miss path |
| B10 | Equal output digests after a rerun stop invalidation downstream. | Edit a comment in the diamond. Only b starts. Then change its object and observe b and d. |
| B11 | A second run with no change runs nothing. | General path with Complete, tested on cold and repeated file builds |
| B12 | After a change of the source set C, the rules that run are exactly the rules whose key changes. | False for consecutive keys with retained successes |
| B13 | will-run is a subset of the executed set, which is a subset of will-run and may-run together. | Test the two bounds separately. Early interruption refutes the first. |
| B14 | Each executed action has one primary reason, and each reason holds in the snapshot. | Check the decision at the visit, including the actual parent digests |
| B15 | An interrupted run records no incomplete output. A run after it gives the result of a clean run. | Interrupt real tools and cut the journal before and after commit. Check recovery. |
| B16 | A change of file times alone runs nothing. | Change source, output and tool times with complete reusable state |

[Reuse](../test/s6/Reuse.kiln) proves B9 for each cache, persistent
key, representative and success, given a path from the lookup to
some success. Transport the decision along that path. The result
is the empty RuleSet. The miss law puts the representative into the
set. For B11 quantify over a Graph 8 8, key assignment, cache and
results. Complete supplies a hit path at each active slot and the
dummy result at each unused slot. Transport the whole lookup
function. The eight decisions combine to give the empty set.
[Instance](../test/s6/Instance.kiln) applies both paths to an alias.
These proofs do not derive Complete from a run of the C program.

Count an action once on its first process start. A repeat sample is
part of the same miss. Lookup for B9, B11 and B16 includes only
valid reusable successes. A volatile tool or force excludes reuse.
Missing data and a previous failed attempt cannot supply a success.
An older intact entry can still hit. Two unchanged volatile builds
both run. B11 and B16 require the same keys and reusable state.

For B12 retain both successful entries. A, B, A gives run, run, hit.
The last key differs from the preceding key and equals the first.
Running it again on an ordinary lookup would conflict with B9. The
owner must choose whether to compare with all eligible keys in the
snapshot or require a fresh key on every change. Keep both entries.

For B13 predict two independent misses. With one worker interrupt
the first before the second starts. The predicted mask is 3 and the
executed mask is 1. With two workers interrupt after both start and
both masks are 3. Recovery starts both in either case. Test the
upper bound on every attempt. Test the lower bound on a completed
successful traversal. On an early failure with two known misses
and one worker, stop starts the first key and keep-going starts
both independent keys. Neither starts a dependent of the failure.
The owner must confirm the completion condition.

For B8 use a common source snapshot and tool responses as in B7.
B7stores also needs the local rank equations. S5 through S7 do not
prove those equations for every C run. A1 cannot supply A2. Trust
the checker, host calls, content digest comparisons and declarations
as stated above. The file tests check outcomes, bytes and digests.
They do not prove the general file laws or the truth of tool output.

[Impact](../test/s6/Impact.kiln) checks the right action on History,
including the order of composition. The file tests compare reachability
with independent closure. The [domain tests](../test/run.c) measure
overlap in the diamond. The [graph tests](../test/graphs.c) use one
fixed rank order for each accepted graph and worker count through
four slots in S6. A separate S7 sweep observes the public scheduler.
Compare each cold, hit and clean run with the S5 executor on the
observed word. Also compare the stores and Trace values for the
fixed and observed words. See the [event checks](../test/observe.h).
Keep the S5 enumeration of legal event orders separate. These tests
give no proof of a real run. The [S8 component](PROOF.md) keeps
its proof hashes separate from file digests and persistent keys.
A cache entry contains no proof link. With `build --session` the
[session statement](SESSION.md#links) has one link for each hit.

## Supplying a traversal to S9

Keep an initial inventory of all eligible cache entries, including
older successes. Check the snapshot and output bindings before the
attempt. The [S9 relation](AIR.md#relation) has room for eight
entries. Never discard an older success to make a proof fit.
The host must establish the inventory and the state of the blobs.
The AIR checks lookup against its commitment. It also checks both
versions of the key recipe above. All candidates must be available
in this profile. A repeated candidate stays in the snapshot. A
manifest name selects the first matching candidate.

Use dry-run before a live comparison. Record the actual starts,
hits, validated outputs, discovery masks and logical visit word.
On a complete traversal, supply the private openings and the
[public statement](AIR.md#encodings) to the prover. Keep digest
witnesses separate from byte mode. A verified proof binds the
steps to the public inputs. The host still checks the processes,
repeated results, staging, journal and publication. Failures and
cuts stay in the file and worker tests. Preserve both B12 and B13
counterexamples. [S12](SESSION.md#state-of-the-code) has links for
hits. `langc --record DIR verify PROOF STATEMENT` writes a use record
for each session that it accepts. It refuses a second use of the run
identifier. The tool `verify` of `langc --record DIR mcp` does the same
check and writes the same record. So does the HTTP route of
`langc --record DIR serve PORT`.

## Verify a session by HTTP

Start the server with the directory of the accepted records and a port:

```sh
build/langc --record DIR serve 8080
```

DIR must exist. The start does not open it, but without it a check that
comes to step 5 gives SESSION_RECORD. The server listens only on 127.0.0.1,
with no TLS. With port 0 the system selects a free port. When the server
listens, it writes its URL to standard output:

```text
http://127.0.0.1:8080/v1/verify
```

The body of a request has three parts: the length of the statement, the
statement and the proof file. The length is a word of 4 bytes with the low
byte first. STATEMENT and PROOF are the two files of
`langc verify PROOF STATEMENT`. Make the file BODY in a POSIX shell:

```sh
n=$(($(wc -c < STATEMENT)))
{
  printf "$(printf '\\%03o\\%03o\\000\\000' $((n % 256)) $((n / 256)))"
  cat STATEMENT PROOF
} > BODY
```

A statement has at most 33688 bytes, so the two high bytes of its length
are 0. Send BODY to the URL that the server wrote:

```sh
curl -i -H 'Content-Type: application/octet-stream' --data-binary @BODY http://127.0.0.1:8080/v1/verify
```

Use `--data-binary`, because `--data` changes the bytes of a file. Give the
type too, because the default type of curl gives status 415. The body of the
reply is the `kiln-verify-v1` line. Accepted has status 200, SESSION_REPLAY
has 409, SESSION_RECORD has 500, and each other refusal has 422. An error of
the HTTP layer has an empty body. See [each status](SESSION.md#http). The
server does one request at a time and closes the connection after the reply.
An interrupt ends the server with exit 130.
