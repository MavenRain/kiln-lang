# Kiln kernel (S7)

The checker reads the whole file and checks that it can print the
syntax. Resolve [imports](STORE.md#imports) before declarations.
Look up local variables and local definitions first. A local name
hides an outer name. Then look up earlier checked declarations and
imports. Last, try the [finite prelude](SYNTAX.md#finite-forms).
Two top level items cannot have the same name. There is no recursion.

## Types and conversion

- `Type n` has type `Type (n+1)`. The source levels are 0 to 65535.
  The checker can represent the successor of the last level. Levels
  must match exactly. A smaller universe does not coerce to a larger
  one. A type must itself have a universe as its type.
- If A has level m and B x has level n in the context x : A, then
  `(x : A) -> B x` has level max(m,n). Use `A -> B` when B does not
  need x. A function gives its domain. The checker verifies the
  annotation and the body, including unused arguments. Application
  checks the argument and substitutes its value into the result type.
- `let x : A := u in v` checks A and u before it checks v with x bound
  to the value of u. A `def` must also give a type and a checked body.
- Conversion uses normalisation by evaluation. A closure saves the
  environment of a binder. Application evaluates the body in that
  environment with the checked argument. Readback opens a binder with
  a fresh neutral variable. Compare functions and paths at a fresh
  variable. Bound names do not affect the result. Neutral applications
  compare their heads and arguments. Definitions unfold. There is no
  equality by sampling the two ends.

## Finite data

Apply [Rule F1](F1.md) before accepting a presentation. Check each
map and observation, all product entries, both unit laws, closure
and associativity. `quot p` forms a type even for a bound presentation
p. An explicit table requires a concrete numbered monoid. The compact
signatures have finite label families and a product on images. Their
data types all use the same quotient rule. Functions still use Pi.

In a check against Fin n or a numbered carrier, a numeral denotes
an element below the bound. It is distinct from an end of I. Without
an expected type, a numeral still denotes an interval end. Check the
capacity as part of the type. Never compare quotient types by class
count alone.

For cell histories compare computed images. For cocells compare the
classes after all observations up to the stated depth. Test a
proposed equality with open variables in the same context. A blocked
operation keeps its operands. Read them back and apply substitution
to them, including when a face restricts a variable. Only closed
descriptions and labels can be shared as constants. See [dependent
paths](../test/s3/dependent.kiln) and [map lookup](../test/s3/map-open.kiln).

## Interval and paths

`I : Type` is the Dedekind interval. Only 0 and 1 are interval
literals. Meet and join form the free bounded distributive lattice
on neutral interval expressions. The checker reduces the end rules
and tests both orders for equality. To test a <= b, split joins on the
left and meets on the right into separate obligations. Flatten meets
on the left and joins on the right. Each remaining meet must share an
atom with the corresponding join. This checks absorption, distribution,
idempotence, commutation and association under binders. There is no
primitive reversal. [Tw(2)](../test/s3/tw2.kiln) is a definition.

`Path A a b` uses the constant family with value A. In `PathP F a b`,
F must have type `I -> Type n`. Check a at F 0 and b at F 1. Each
path type has the level of its family values. A path of types needs
the universe that contains those types.

- `line (i : I) => u` checks u at F i for a fresh i. Check both
  substitutions u[0/i] and u[1/i] against the declared ends. Stop
  at the first wrong end before computing the next one. When
  there is no expected path, infer the family from the type of u and
  the ends from u itself.
- `at p r` requires a path p and r : I. Its type is F r. It substitutes
  r in a line. At 0 or 1 even a variable path gives its specified end.
- `refl` requires an expected path, a constant family up to conversion
  and convertible ends. It denotes the constant line at the first end.
- A `law` must have a type that reduces to an outer Path or PathP.
  Only a checked witness adds one to `laws_discharged`. A `def` with
  a path type does not add to this count.

## Finite transport

`transport F r s u` checks the family, r and s in I, and u at F r.
The result has type F s. Equal indices give u. A family that reduces
to a constant at a fresh dimension also gives u.

The kernel also supports movement from 0 to s in families of paths in I.
Write F t as `Path I (L t) (R t)` up to conversion. For a fresh t
and a path coordinate j, form

```text
B t j = join (L t) (join (at u j) (meet j (R t)))
```

Require B 0 j = at u j, B t 0 = L t and B t 1 = R t by conversion.
Return the line j with body B s j. These checks use fresh variables.
They do not assume an order between the ends. This rule can take
`refl` in `Path I 0 0` to the line j with body `meet j s` in
`Path I 0 s`. Refuse other changing families or a failed filler.
There is no general coercion between types.

## Homogeneous composition

`hcomp A b {i = 0 => u, j = 1 => v}` composes from 0 to 1. Check
A as a type, b at A, and each tube as a total function of type
`I -> A`. An interval guard must give a bound variable or an end.
A qualified name or a pinned reference can supply an end.
A face fixes the guard to 0 or 1. A constant guard makes the face
always active or absent. Check the tube type even on an absent face.

For each active face, restrict the context to the face and require the
tube at 0 to equal b. On each nonempty intersection, require equality
of the tubes at a fresh dimension. Opposite ends of the same variable
do not intersect. This includes checks of repeated faces. Use the
restricted types of later variables in the context.

- A face that holds everywhere gives its tube at 1. An empty system
  gives b. If all tubes equal b on their faces for a fresh dimension,
  return b. These rules work at every checked type.
- For a moving partial system at I, evaluate each tube on its face
  at fresh t. Read the result back as v. Check that each free variable
  in v still has the same type in the outer context. Check the free
  variables of its type first. Refuse an invalid change of context.
  This step keeps values outside the face out of the result.
- Start with b. For each upper face i = 1 join in `meet i v`. For
  each lower face i = 0 join in v. Call the result H t. For a lower
  face i = 0, set i to 1. The base and the upper faces alone must
  absorb its contribution. Other lower faces can disappear at the
  same time. This checks that an
  absent face leaves no extra value. Require H 0 = b in the full
  context. Require H t = u t on each face for fresh t. Return H 1.
  This rule can refuse a system even when another extension exists.
  In particular, opposite faces cannot introduce interval reversal.
- Refuse a moving partial system at another type or a failed extension.
  No open box is an axiom. The result is checked data in the fragment.

## Bounds and diagnostics

The [syntax limits](SYNTAX.md) apply first. The kernel starts each
item with 65536 units. Entry to a recursive check, evaluation, readback
or conversion, arena allocation, and steps of searches, numeral scans
and boundary loops use fuel. Allow at most 384 active kernel calls and
524288 kernel arena slots per file. The arena holds terms, values,
environments, declarations and faces. Release it after the file.
Finite descriptions also use a bounded allocation list. Charge fuel
for each 64 bytes or part of 64 bytes. Check each search, table scan,
product triple, state refinement, arithmetic loop and readback within
the item budget. The [F1 limits](F1.md#bounds) apply as well.
Exhaustion gives `CHECK_FUEL` at the start of the current item.
There is no retry or automatic increase. Split the work or simplify
the term. Read each decimal with a bound before multiplication.

| Code | What to check |
| --- | --- |
| NAME_UNKNOWN, NAME_DUPLICATE | Local scope, declaration order and unique top level names |
| TYPE_EXPECT, TYPE_MISMATCH, NOT_FUNCTION | Type formation, annotations and application |
| LEVEL_RANGE, INTERVAL_END | Universe level or interval literal outside its range |
| LAW_TYPE, PATH_EXPECT, PATH_FAMILY | Outer path, path argument or family type |
| PATH_BOUNDARY, REFL_EXPECT | End at 0 or 1, constant family and expected path |
| TRANSPORT_FILL | Unsupported movement or failed boundary checks |
| FACE_DIM, FACE_BASE, FACE_OVERLAP, HCOMP_FILL | Guard, base, intersection or extension |
| CHECK_FUEL | Work, recursion or arena limit |
| FINITE_ARGS, FINITE_TYPE, FINITE_BOUND | Full argument list, concrete data type and capacity |
| FINITE_INDEX, FINITE_DIGITS, LIST_FULL | Element range, decimal size and remaining length |
| MONOID_EXPECT, MONOID_TABLE, MONOID_SIZE, TW_LIMIT | Concrete monoid, numbered fields and carrier size |
| MONOID_UNIT, MONOID_TOTAL, MONOID_CLOSED, MONOID_ASSOC | Two-sided identity, complete table, range and associativity |
| FIELD_MAP, FIELD_TYPE, FIELD_LIMIT, FIELD_DUPLICATE | Total field tables, finite alphabets, field count and unique names |
| CELL_EXPECT, CELL_FIELD | A cell history and a name in its signature |
| COCELL_EXPECT, OBS_DEPTH, OBS_FIELD, OBS_LIMIT | Behaviour, depth bound, field name and number of queries |
| SELECT_INDEX, SELECT_SIZE | Nonempty finite index and one branch per label |
| COUNT_EXPECT, COUNT_LIMIT | Symbolic ordinal and cost of conversion |
| TRACE_BOUND, TRACE_INPUTS | Action count and concrete inputs for each key |
| CONTRACT_TYPE | The contract annotation must give a path or Bool |
| TEST_FALSE | A test or Bool contract must give true |
| NOT_YET | A bare string term |
| AIR_TYPE | A prove annotation must give Graph n k |
| AIR_SOURCES | The graph reads more than eight distinct source locations |
| AIR_LIMIT | The layout needs more than 2048 rows before padding |
| AIR_NAME | The checked file has no prove item with the requested name |

## Checked prefix

After a successful parse and print, `parsed` counts the whole file.
A syntax fault takes precedence. Only a complete import, definition,
tool, rule, target, prove item, test, contract or law adds one to `typed`. A failed
import contributes nothing. Do not include items in other files.
On the first fault, `check --json` stops and gives the counts up to
that item. Empty files and comments pass.

For `prove`, require a closed graph after checking the annotation
and body. Compile its [bounded layout](AIR.md#rows). Add the padded
height to `circuit_rows` once per successful declaration. A later
fault keeps these rows. A failed declaration adds zero rows. Two
declarations of the same graph each count once. The item binds
its graph value for later terms. No proof bytes or tool results
enter conversion. The check discharges no law by itself.

Check the whole witness of a law before adding one to
`laws_discharged`. Check a Path or PathP contract by the same rule.
Keep its result as a contract. Only a law adds to the law count.
For a test, check a closed term at the Bool quotient. For a contract,
check the annotation first. If it gives Bool, do the same bounded
test. Add one to `tests_passed` only after the value equals true.

For a [store update](STORE.md#writes), the kernel can check other
independent obligations after a failure. Do not add the failed item
to the environment. Keep the first diagnostic. Commit no results
from a failed transaction.

## Checked build values

Check a build item annotation before its body. Require the right
quotient, including the bounds in a Graph. Check location formation
and substitution under a variable root. Check each write only with
a known output root. Validate a closed rule and the whole graph
before making the corresponding label available. Use the same checks
on resolved imports. See [the build guide](BUILD.md) for the error
order, finite views and law statements.

Only immutable graph labels can share a decode in one kernel. Charge
the finite arena and the lookup steps. Retain the operands of a
neutral view in the code, including the root of a location family.
No build operation produces a path witness. The [general laws](../test/s5/Laws.kiln)
and [rank argument](../test/s5/Determinacy.kiln) use the ordinary
rules for functions, conversion and paths.

## Checked effects

Use [the file guide](RUN.md) for the result families. Check each
effect as one cell with a closed rule, operation, arguments and
precise result index. A read, digest or list must name a location
given by `readArg`, `discoverArg` or `packArg` of that rule.
A package grants access to the package file alone. A write or
removal must refer to one of the rule's output locations. Keep
the root role in each check.
Preserve the result label in conversion and program readback.
Do not evaluate a file or launch a tool in the kernel.

On a present value `isSome` gives true. On none it gives false.
Keep an open lookup neutral. A finite choice among present values
is present. Move the choice to the payload and retain its index.
This gives the pointwise lookup step of the
[B9 and B11 proofs](../test/s6/Reuse.kiln). It does not identify
unknown keys. See the [instance](../test/s6/Instance.kiln) and the
[failed reuse claim](../test/s6/falseReuse.kiln).

The [worker paths](../test/s7/Workers.kiln) compare one serial
word with one early release. The proof keeps the Trace family and
the occupied and free lane sets. The [policy path](../test/s7/Policies.kiln)
checks alias equality, the first slots and the dependency edge.
The [compiler paths](../test/s7/Compiler.kiln) keep command and
effect types and the ordered digest function. They use a checked
source location for `packArg`. Only the file runner reads a package.

## Limits of the claim

Strings are literal arguments. There is no general string type.
Execution in S5 is a pure model with supplied input and result values.
In S6 and S7 the C runner interprets checked effects after the full file
passes. There is no kernel derivation of every host transition.
The [S8 verifier](PROOF.md) is a separate C component. No kernel
rule calls it. S9 compiles a circuit in the checker and proves
steps on the host. S12 still needs a proof for each run.
A path alone gives no zero-knowledge evidence. Glue,
univalence, local truncation and the proposed primitive Tw(2) are
outside this fragment. There is no claim of a model or canonicity
for the full kernel. See [the plan](PLAN.md) and design sections 13
and 14 for open choices and risks.
