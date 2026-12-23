# Kiln build model (S5)

## Sources and scope

The starting point is [Build Systems a la Carte](https://www.microsoft.com/en-us/research/wp-content/uploads/2018/03/build-systems.pdf)
by Andrey Mokhov, Neil Mitchell and Simon Peyton Jones, ICFP 2018,
article 79, [DOI 10.1145/3236774](https://doi.org/10.1145/3236774).

- Sections 2 and 3.6 separate correctness from minimal work. Keep the
  initial sources fixed. Compare the results of needed tasks with
  their values on the final inputs. At most one start per key is only
  one part of minimality. S5 checks that part. S6 owns invalidation.
- Sections 4.1 and 4.2 separate the order of tasks from the decision
  to reuse a result. Static dependencies permit a topological order.
  Kiln checks ranks and can vary the order of independent tasks.
  A verifying trace tests previous results. A constructive trace also
  supplies a value. S5 models the latter with explicit digest results.
  Keep immediate inputs in the key to allow early cutoff. A record
  of leaf inputs alone can lose this property. Kiln's Trace quotient
  observes event order. It has a different purpose from a cache record.
- Section 6.3 treats a choice of results. A1 restricts reads. It does
  not require repeatability. Compare orders for the same successful
  choices, one per action, with the same input snapshot. Two distinct
  choices of one output already refute unconditional store equality.
  To compare independent executions one needs A2 or an equivalent
  condition. A failure or interrupt can also change the completed set.

In [Erdweg, Lichter and Weiel, OOPSLA 2015](https://www.mathematik.uni-marburg.de/~seba/publications/pluto-incremental-build.pdf),
sections 3 and 4, a generated file must have a unique owner. A read
must respect the builder that provides that file. File stamps can
depend on content. Changes to a builder matter. Kiln uses static
input edges, unique output owners, content digests and an explicit
tool digest. It refuses cycles. The [file runner](RUN.md) supports
discovery within a declared set. Assume a stable snapshot and no
external writers.

The [Ninja manual](https://ninja-build.org/manual.html) describes
pools and the restat rule. A job limit is independent of whether a
dependent task stays in the queue. Kiln counts active actions. The
criterion for reuse is the digest of each input. Restat uses times.

[Bazel remote caching](https://bazel.build/remote/caching) separates
action results from the bytes in a content store. The guide warns
about external tools absent from the key. Bind the tool, arguments,
environment, work directory, limits, inputs and outputs. S5 accepts
explicit model state. There is no content service, persistent action
cache, process, sandbox or evidence of tool correctness here.

These sources guide the model. They do not prove any Kiln law.

## Items and values

Give each item a name, a type and a checked body. Use the ordinary
rules for scope, imports, applications and comments.

```text
def src : Root := sourceRoot "src"
def out : Root := outputRoot "obj"
def file : Loc src := loc src "main.c"
def obj : Loc out := loc out "main.o"
def h : Digest := digest "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
tool cc : Tool := program "/tools/cc" h true
def opts : Settings := settings (loc out "work") (limits 30 1024 512) nil
def cmd : Cmd := command cc opts (cons (readArg file) (cons (writeArg obj) nil))
rule compile : Rule := action cmd (cons (output obj) nil)
target all : Graph 4 2 := graph 2 (cons compile nil)
```

The three item forms require Tool, Rule and Graph respectively.
An annotation can use a type alias. Build constructors check finite
data. Use a complete application. A function can pass on a variable
label. `Loc r` and `loc r path` retain a variable root. Operations
that inspect the root or construct a command, rule, graph, run or
selected point need closed labels. No general string type is implicit.

| Type | Constructor and bound |
| --- | --- |
| Root | `sourceRoot name` or `outputRoot name`. A name is a segment of 1 to 16 bytes. The two kinds of root are disjoint. |
| Loc r | `loc r path` under one Root. Use 1 to 8 segments, at most 63 bytes in the relative path. |
| Digest | `digest hex` with exactly 64 lower case hex digits for SHA3-256. |
| Tool | `program path digest flag`. Use a logical absolute program path. The flag declares determinism. |
| Limits | `limits seconds stdout stderr`. Use 1 to 65535 seconds and 0 to 65535 bytes per stream. |
| Binding | `binding name value`. Use an ASCII identifier of 1 to 16 bytes and a literal value. |
| Settings | `settings dir limits env` with a location, Limits and a list of up to 8 Binding values in strictly increasing name order. |
| Arg | `literal text`, `readArg loc`, `writeArg loc`, `discoverArg loc` or `packArg loc`. Each location keeps its root. The last two require sources. |
| Output | `output loc` declares one destination under an output root. |
| Cmd | `command tool settings args` with at most 16 ordered arguments. |
| Rule | `action cmd outputs` with 1 to 8 distinct declared outputs. Every write argument must be in the list. |
| Graph n k | `graph workers rules` with 0 to n rule slots, 1 to k workers, 0 <= n <= 8 and 1 <= k <= 8. Give a list of rule references in slot order. |
| Run n k | `schedule graph events` with one start and one finish for each distinct action. Write +i for a start and -i for a finish. Use the first slot i of that action. |

Use letters, digits, underscore, hyphen and period in a segment.
Refuse empty segments and the segment `..`. Discard `.` in a path.
Keep at least one segment. Count bytes and segments before this step.
A root name cannot be `.`. An absolute tool path has one leading slash
and the same limit on the rest. Each literal is at most 63 printable
ASCII bytes after decoding. A quote and a backslash need an escape.
The names of roots designate distinct input and output trees.
There is no lookup of a host path. An input under a source root
declares that source. All other reads require a producer in the target.

A Rule can be a library value before its producers are selected.
A Graph closes that interface. Check the declared slots in order.
Use the first equal action as the representative of all its names.
Action identity includes the whole command and the ordered outputs.
Two different actions cannot provide the same location. Build an
edge for each produced input. The rank of a leaf is zero. Use one
plus the greatest predecessor rank at each remaining vertex. Reject
a cycle with the ordered loop. This gives a rank in Fin n even if
the order of declarations is the reverse of the order of use.

The result map for action requires exit zero and all and only the
declared outputs. A failed action has no publication. A false
determinism flag disables reuse. This flag is a declaration, with no
evidence that the tool implements A2.

## Check and plan

Use `build/langc check --json FILE` for a checked prefix. Use
`build/langc plan FILE TARGET` for the named target in that file.
Both accept the usual `--db FILE` option before the command.
Both parse and print the whole file first. They use the same import
and checking order. A later bad law prevents the plan. Each refusal
gives one `kiln-check-v1` line and the first diagnostic on standard
error. A language refusal exits 1. A file fault exits 2. Use
`PLAN_TARGET` at 0, 0 only after a complete check if the name does
not identify a target.

A successful plan exits 0 with one `kiln-plan-v1` line and empty
standard error. List the two capacities, actual worker count, slots
and actions. Each slot pairs a name with a representative number.
Use the reference spelling when available. Use `slotN` for a value
without source names. List the rank, logical tool path, ordered
reads, outputs and producer keys for each action. Select up to the
worker count from the ready keys by rank, then number. Finish a
batch before selecting the next. The [diamond plan](../test/s5/diamond.plan)
has three batches. This is a static plan. It takes no file snapshot
and makes no hit prediction.

For a rule, check the command and then the output list. Reject a
write to a source at its introduction. Reject an empty list, repeated
outputs and write arguments outside that list. For a graph, check
the annotation and worker count, then the slots. Reject conflicting
writers before looking up inputs. Look up inputs in slot and argument
order before checking ranks. Trace a cycle in producer to reader
order. Keep the locations on the loop. Never insert a failed member
in [the checked store](STORE.md).

| Fault | Condition and fixed check |
| --- | --- |
| `CYCLE` | [back and b](../test/s5/cycle.kiln) form a [loop](../test/s5/cycle.expected). See also the [eight-rule hint](../test/s5/longCycle.expected). |
| `DUP_OUTPUT` | Two [different rules](../test/s5/duplicate.kiln) write [one location](../test/s5/duplicate.expected), or a rule repeats a destination. |
| `MISSING_INPUT` | A [read](../test/s5/missing.kiln) has [no producer](../test/s5/missing.expected) and is outside the sources. |
| `OUTPUT_IN_SOURCE` | A [write](../test/s5/source.kiln) names a [source](../test/s5/source.expected). Applies also to an isolated Output or write argument. |
| `WRITE_UNDECLARED` | The [command](../test/s5/undeclared.kiln) has a [write outside the output list](../test/s5/undeclared.expected). |
| `CAP_EXCEEDED` | A [slot](../test/s5/cap.kiln) is [over the bound](../test/s5/cap.expected), or a worker count, type bound or command limit is invalid. |

`BUILD_TYPE` rejects a wrong item type. `BUILD_ROOT`, `BUILD_LOC`,
`BUILD_DIGEST`, `BUILD_TOOL`, `BUILD_TEXT` and `BUILD_ENV` check the
fields above. `BUILD_OPEN` requires closed data. `BUILD_OUTPUT`
requires outputs. `BUILD_SLOTS` requires the slot list form.
`BUILD_POINT` rejects an invalid selection. `SCHEDULE` rejects an
invalid event word. The ordinary rules for type mismatch, operation
arity, `LIST_FULL`, `FINITE_INDEX` and [kernel limits](KERNEL.md)
also apply. See the [fixtures](../test/s5) for positions and hints.

## Values and observations

Use the [F1 write presentations](F1.md#build-presentations) for
the build types. A normalized location includes its root and role.
The role stays in the label even if the two names have the same
bytes. A later runner must bind the roles to disjoint trees. A
Digest and a Word256 have the same number of classes and different
presentations. A command keeps an ordered argument vector and a
map encoded as a sorted list. A repeated read keeps its position.

A key is the first slot of an action. For bounds n, k use `Fin n`
for a key, `Fin k` for a worker, `Fin (2n)` for an event index and
`Fin (2n+1)` for a cut. Here the formulas stand for literal bounds.
Count events from zero. Cut t follows t events. A run uses at most
16 events in at most 32 bytes. An unused cut past its end is idle.
Write a schedule as one string, for example `"+0-0+1+2-2-1+3-3"`.
Keep a set of starts and finishes. At a start require a new key,
all its producers in the finish set and a free worker. Take the
lowest free worker. At a finish require an active key and release
its worker. Require every key to finish.

| Form | Observation or selection |
| --- | --- |
| `actions g` | The representative keys as a RuleSet n. |
| `dependencies g i` | The direct producer keys of i. Empty for a slot outside the active keys. |
| `events s` | The S3 Trace with the direct producer sets of this closed run's graph. |
| `input l`, `sourceFile l` | An Input or a SourceFile. The second requires a source root. |
| `outlet g l`, `inlet g l` | An Outlet or Inlet selected from the graph's actual writes or reads. |
| `launch s i`, `delivery s l` | A Launch for a representative key or a Delivery at a declared destination. |
| `occupant a t` | An Occupant for a Launch a that is active at cut t. |
| `graphOf s`, `runOf a`, `keyOf a` | The graph of a run, the run of a launch and its key. |
| `site d`, `commandOf w` | The Outlet of a delivery and the command of an outlet. |
| `rankCut g i` | Producers of i and the other keys of strictly lower rank. |
| `finishCut a` | Required producers and the other finishes before a start. |
| `laneCut s t` | Busy and idle workers at a cut, both RuleSet k values. |
| `ownerCut w`, `originCut r` | A selected output to key binding or input to origin binding, with the remaining map. |
| `startCut a`, `workerCut j` | A selected key to start index binding or worker to active key binding, with the remaining map. |
| `readValues w src f` | The ordered digest list read by the producer at w, computed by rank. |
| `otherWrites d src f` | The map of all other publications, computed in finish order. Keep the selected value for downstream reads. |
| `finishStore s src f` | The full map from Output to Digest, computed in finish order. |

The point types Outlet, Inlet, Launch, Delivery and Occupant each
take n and k. A set partition is a Prod of two RuleSet values.
A map selection for A and B has type `Prod (Prod A B) (Map A B)`.
Its first pair is the selected binding. The second component omits
that binding. An origin is `Sum SourceFile (Prod Output (Fin n))`.
Labels keep the base graph or run and the selected index. A point
on an absent action or file cannot be constructed.

## Kernel laws

The [general file](../test/s5/Laws.kiln) uses variables. Its graph
and run types have bounds 8 and 8. Each smaller valid label also fits
these bounds, with its actual worker count and event word unchanged.
There is no implicit conversion between two different capacities.
Empty graphs have no selected points. The [point checks](../test/s5/points.kiln)
exercise the operations on closed labels. Neither these checks nor
the graph sweep supply a general witness.

- B1. A producer is in the strict lower rank set. The Path expresses
  inclusion by union. A directed cycle would strictly increase the
  rank and return to the same rank.
- B2. Each output has exactly one owner. At an arbitrary Outlet,
  lookup in the owner map gives the selected key. Map values are
  single valued. The constructor rejects a second distinct writer.
- B3. At any Inlet the read map gives a source or a destination
  paired with its producer. The result is present in both cases.
- B4. At any Launch the required set is included in the set of
  earlier finishes. As in B1 the law uses union with the full set.
- B5. At any cut the busy set is included in the actual worker
  pool. [B5unique](../test/s5/capacity.kiln) also proves that the
  same worker in the same allocation has the same occupant. Its line
  looks up the worker along the given path of worker and map pairs.
  Each active key has a lane. This gives an injection into the pool.
- B6. Lookup at each launched key returns its one start index. The
  checked run requires one start and finish for each key. A repeated
  start fails even after the first finish.
- B7. Fix a source function `SourceFile -> Digest` and an action
  response `Cmd -> List 16 Digest -> Output -> Digest`. The command
  contains its tool. The vector contains just the declared reads.
  With these choices, schedules on the same graph have the same
  output map. The pointwise path uses a Path between the selected
  graph and output pairs. It observes one binding, with every other
  write in the rest of the map. The rank calculation supplies the
  selected binding. See [whole maps](../test/s5/coherence.kiln)
  for the three diamond orders with arbitrary sources and responses.

### The whole map in B7

[B7stores](../test/s5/Determinacy.kiln) compares `finishStore` on
two runs directly. It takes a path between their graphs. The two
runs can have different words. The local hypotheses are explicit.

1. Supply a common response for each rank. It takes the graph, source
   function, action response and previous map. At a rank add each
   output of that rank to the previous map. An empty rank keeps
   that map.
2. Give the seven intermediate maps of each run. Start with the
   empty map and end at its actual finish map. `Local` says that at
   each rank the computed next map can be replaced by the observed
   next map in any type family over maps. This is Leibniz substitution
   for one local equation. Identity works for convertible maps.
3. `advance` takes a path between two prior maps. Apply the common
   response along the graph and prior map paths. Substitute the two
   observed results at its ends. `unique` composes eight such steps
   from reflexivity on the empty map. The outer line uses the resulting
   path at dimension i. There is no premise equating the final maps.

For the [diamond instance](../test/s5/rankProof.kiln) compute each
cumulative rank directly from the declared data. This recomputation
can ignore the previous map. The two local substitutions check by
conversion, including the actual final map. Specialize the general
witness to the two schedules. The [false prefix](../test/s5/wrongLocal.kiln)
does not type check. The [independent choices](../test/s5/choices.kiln)
do not give an unconditional path.

The mathematical link is induction on rank. Leaves read the common
snapshot. For the next rank B4 gives all earlier producer finishes.
B2 protects their outputs from another write. By the induction
hypothesis their digests agree. By B3 and A1 these and the fixed
sources and tool suffice. Use the same chosen action response on
these arguments. The new outputs agree and their destinations are
disjoint. Thus grouping the finished writes by rank gives the local
equations. B5 bounds concurrency. B6 ensures each binding is produced
once. A1 alone cannot make two independent choices agree. Use A2
for separate deterministic executions.

### Limits of the argument

The paths rely on the checked label domains, the meaning of each
partition and the projection code. S5 trusts their C implementation.
It adds private label data, compact presentation and operation cases
to the finite evaluator. There is no new proof rule, equality axiom,
primitive Tw(2) or path constructor. The file for B7 does not derive
`Local` for every schedule from the C implementation. The general
refinement from C validation and execution to these observations is
still missing. The kernel has no general induction or canonicity
result. The model proves nothing about an external tool's actual
reads, writes or determinism. No host run or zero-knowledge proof
is part of S5.

## Pure reference execution

The [C interface](../src/build.h) takes a validated BuildGraph and
a ModelInput. Give at most 128 distinct source locations with digests
and times, at most eight previous successful entries and one outcome
per representative. An outcome reports success, tool failure or
interrupt and at most eight writes. Supply checked finite strings,
digests and earlier entries from the model. The model has no parser
for arbitrary C memory. It does not access files named by an action,
spawn processes or consult a clock.

Use SHA3-256. A number is a four-byte little-endian field. A text
field is its byte count followed by its bytes. A location is the
source bit as a number and the path as text. For a literal use zero
and the literal text. A digest field is its lower case hex text.
Records fit in 4096 bytes.

- The command record starts with `kiln-command-v1`. Give the tool
  path and determinism, directory, seconds, two stream caps, number
  of environment bindings, sorted name and value pairs, argument
  count, arguments, output count and ordered destinations. An argument
  has a tag (literal 0, read 1, write 2) followed by a location field.
  Discovery adds 3. A source package adds 4. For a package the
  reference uses the supplied file digest as one ordered input. It
  does not expand a package or launch a tool.
- The action record starts with `kiln-action-v1`. Give the tool digest,
  command record digest and each read digest in argument order.
  Include each discovery candidate in that order. A missing candidate
  has a zero-length text field. An empty file has its full digest.
  The reference tracks the candidates and leaves the tool's discovery
  report to the [file runner](RUN.md).
  A slot number is never a digest. The time is absent from both records.

`model_predict` uses the sources and previous successes. Visit ranks
in order. Block a missing required source and its dependents. If a
producer can rerun, put its consumer in may-run. Otherwise compute
the key.
A matching deterministic result is a hit. A known miss is in will-run.
The prediction reads no outcome. A changed declared input with the
same new output can turn a downstream may-run into a hit.

`model_run` checks the entire event word. For each start use only
successful results of this run for produced inputs. Look up an old
success by key, even if its slot moved. On a miss, record the first
applicable reason. Prefer a volatile tool, no previous result for
these destinations, changed tool digest, changed command or first
changed read, in that order. Name the tool on a tool change and the
location on an input change. A hit supplies the previous outputs.
Only a miss consumes an execution slot in the model.

At finish require each declared destination exactly once. Restore
declaration order. Reject an undeclared, repeated or missing write
even after exit zero. Publish all writes or none. A failed action
blocks its dependents. Other independent actions can continue.
An interrupt also stops new starts and cancels remaining executions.
Keep an older complete success for the same destination list separate
from this run's inputs. Drop unused slots. A lookup through an alias
returns the representative result. Never record a failure as a hit.

The [tests](../test/model.c) predict before each run and check both
inclusions. They cover an interrupt after the known misses start.
An earlier external stop can prevent a known miss on an independent
branch from starting. Do not infer B13 for an arbitrary aborted run
from these cases. See the [completion condition](RUN.md#laws-and-evidence).

## Independent comparison

Number all binary dependency matrices of size n by n for n from
0 through 4. Include loops. For each k from 1 through 3, compare
cycle detection with transitive closure. Verify every reported loop
and every direct edge, rank and batch. For an acyclic graph enumerate
all legal orders of starts and finishes using the matrix. Compare
with the plan run, including the ordered read digests, outputs, keys,
trace, worker count and lane assignments at every cut.

Count the orders again without traversing any graph. After s starts
and d finishes, a start has (n - s) * 2^d choices when s < n and
s - d < k. Choose one fresh key and any subset of the finished keys
as producers. A finish has s - d choices. At d = n count one word.
This counts each matrix and word pair once. The sweep covers directed
edge sets and the chosen explicit outcomes. It does not enumerate
source contents, commands, failures or all graphs up to the S5 cap.

[S6](RUN.md) uses the same command and action record for an ordinary
rule. The file runner verifies tool bytes and supplies measured
digests. It retains multiple complete keys. Discovery adds tag 3
and a new domain. Keep the reference comparisons within the shared
S5 domain. S6 also covers `dry-run`, `explain`, `impact` and B8
through B16. [S7](WORKERS.md) keeps the static batches in the
plan. A file build can release a consumer while an unrelated
action is still active. The comparison checks the observed word
and the fixed word on the same explicit inputs. Keep the constraints and
open risks in [the design](DESIGN.md) and the [proof gates](PLAN.md).
The [S8 proof component](PROOF.md) takes no schedule. Planning
still starts no process.

## A graph for a proof

Use a separate name for the [S9 circuit](AIR.md). For example,
after checking a target `all` at Graph 4 2, declare
`prove steps : Graph 4 2 := all`. The graph still has four slots
and a worker cap of two. The new declaration is a checked use
of the graph. The commands `plan` and `build` still take `all`.
The proof command takes `steps`.

Keep the first slot of each distinct rule as a graph key. For
the persistent key, hash the exact command, tool and read fields.
Bind the output digests to that key. Check one logical visit for
each representative. Use the actual worker count. Require each
direct producer to finish successfully before a consumer starts.
Compare the supplied outcomes under both orders of the
[model](../test/air_live.c). Keep the assumptions for B7 and
B7stores. Passing the proof check cannot supply a missing premise.
