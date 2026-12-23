# The checked code store (S4 through S9)

Use one SQLite file, `kiln.db` in the current directory. To select
another file put `--db FILE` before the verb. No server is required.
Use regular files. Only `add` can create a database. Share a closed
database. Leave the SQLite journal next to it during a write. A
failed first add can leave an empty file. It leaves no checked rows.

```text
langc check --json FILE
langc add FILE
langc update FILE
langc rename Module.old new
langc export DIR
langc query name NAME
langc query hash HASH
langc query refs KEY
langc query callers KEY
langc query type KEY
langc query dependents KEY
langc query find-by-signature TYPE
langc query history NAME
langc query affected NAME
```

Use a qualified name or a unique short name for NAME. A KEY is
a name or a full SHA3-256 hash. In source put # before the 64 hex
digits. In a query, a definition hash can have a leading #. A KEY
with 64 hex digits selects a hash. Use a qualified name if a short
name has that form. The output uses lower case. Use one argument
for TYPE.

## Imports

Read and print the complete syntax first. Resolve imports in order,
before checking any declarations. A file takes its module name from
its last path component without the .kiln suffix. Use a name or a
dotted name for a stored module. A member is a simple name. The
whole qualified name, with dots, must fit in 255 bytes. Names are
case sensitive. The imports of a file stay
local to that file. A module does not re-export its imports.

- `import "dir/Base.kiln"` loads a file relative to the importing
  file. Check the entire file, even if the caller needs only one name.
- `import "dir/Base.kiln" (a, b)` exposes just a and b. A private
  helper still has a hash and its original checked dependencies.
- `import Base` reads a module by name from the database. There is
  no search path. All three forms above expose both short and
  qualified spellings of each visible name, such as a and Base.a.
- `import #HASH as pin` gives one checked definition a local alias.
  A bare #HASH in a term also pins the exact value. Neither kind
  of pin follows an update. The hash must already be available in
  the checked prefix, an imported file or the database.

A local binder hides an outer name. A field name stays in its
signature. Earlier declarations and imports precede prelude names.
Qualify a short name shared by two imports. The checker refuses a
use that is still ambiguous. A declaration cannot hide an import.
Do not repeat a name in a selection or use the same alias twice.
Importing the same member twice is harmless. Identify a source by
device and inode to catch cycles through other path spellings.
Use no forward references.
A successful import counts as one typed item in the importing file.
Do not add the imported file's counts. A syntax error takes precedence.
Count only the completed prefix on a later fault. Give one diagnostic.
See [the syntax guide](SYNTAX.md) for the four forms and their order.

## Obligations

A [prove item](AIR.md) has kind `prove`. Store the checked graph
as a program and record the layout check as an obligation. Repeat
the check on replay and on each affected update. A true result
means the declaration fits the circuit. It supplies no run,
private input, external root or proof. See the
[successful replay](../test/store/airUpdate.expected) and
[failed update](../test/store/airLost.expected).

A `test t := b` checks b at the built-in Bool quotient. Evaluate b.
Require true. A contract has a checked annotation. For Path and PathP,
check the whole witness with the law rules, including both boundaries.
For Bool do the same one closed check as a test. Express a bounded
precondition and postcondition in that expression. There is no search
for inputs. Refuse other contract types. Only a successful law item
increases laws_discharged. A successful test or Bool contract increases
tests_passed. A path contract counts as a typed contract. Each kind
has its own result in a write. The check command keeps one
`kiln-check-v1` line.

## Content

Use the canonical printer with the following changes. Omit comments
and replace the top level name by _. Give each named binder the
name _vN, where N counts enclosing named binders. The domain of a
binder is outside its scope. So are the annotation and value of a let.
Keep field names, primitive names, argument order and literal values.
Replace each global use, even in a type, by # and its definition hash.
Print one item with its final LF. Prepend `kiln-v1` and LF. Hash the
result with SHA3-256. To hash a type prepend `kiln-type-v1` and LF to
the resolved type and append LF. The implicit test type is Bool.

For example the bytes `kiln-v1\ndef _ : Bool := true\n` give
`5c961bd560aacc8f494be12a924c1b15325b277ecb255053d6e9aa0860571cc7`.
The bytes for Bool give
`1e2a77997ae8e83188f31b8081f23e14289797b7c9cec3e2f4d6555e9cdf562d`
as the type hash. Whitespace, comments, names of definitions, module
names, aliases and bound variable spellings do not select a version.
A change of dependency hash changes the caller hash. Repeated uses
give repeated slots. A live use and a pin to the same content have
the same bytes. Their update rules differ.

The name of a field in a presentation is part of its signature.
The spelling of a local variable is not. See the [field and binder
inputs](../test/store/Build.Tools.kiln) and the [fixed hash
vectors](../test/digest.c). This identity uses resolved syntax.
Conversion of two terms does not imply equal hashes.

## Tables

| Table | Content |
| --- | --- |
| modules | One row per module |
| names | Stable member number, module, name and current hash |
| defs | Hash, kind, resolved item, resolved type, type hash, checked program, reuse flag and checksum |
| deps | Caller hash, slot and dependency hash, in reference order |
| links | Caller number, slot and target number for each live use |
| history | Sequence, member number and accepted hash |
| obligations | Number, kind and current hash of each test, contract, law or prove item |
| results | Sequence, member number, kind, hash and success for each committed check |

The definitions and their hash edges form a directed acyclic graph.
Keep old versions for history and pins. A live slot follows its
target number. A pin has no live link. Thus two names with equal
hashes can change independently. Append history when a member first
appears or changes hash. A rename within a module changes one name
row. Its member number, history, callers and results stay the same.

Store the checked program as a graph with numbered objects, explicit
little-endian words and dependency slots. Rebuild binder keys relative
to a fresh base. Evaluate the program with the checked dependencies
for this version. Verify the text and type hashes, ordered edges and
program checksum on load. The checksum detects damage. Use a trusted
database. There is no signature on a file from another party.

## Build items

Keep `tool`, `rule`, `target` and `prove` as distinct kinds in the resolved
form and the text view. Apply the same [kernel checks](KERNEL.md)
to a file, a resolved member and a changed caller. A build label can
contain an escaped quote or a literal hash mark. Count and replace
only hash tokens outside strings. Preserve live and pinned slots
through types, commands, rule lists, graph views and path witnesses.
Keep the use spelling for diagnostics. A stored live use obtains the
current member name. A pin retains its hash.

The program format extends the S4 tags for presentations, literal
labels, size expressions and operations. Check the same bounds on
readback. Use this compiler to open files that contain build items.
The store contains checked code. It has no action results or blobs.

Changing a body with an unchanged type can still invalidate a target.
See the [missing producer](../test/store/lost/Bake.kiln) and
[changed root](../test/store/off/RootShift.kiln) updates. Both
block a dependent law and roll back all tables. The
[replay test](../test/store/ReplayBuild.kiln) and
[rank proof](../test/s5/rankProof.kiln) also run after text export.

S6 adds checked requests and typed process cases. Preserve the
result indices, the rule and its read, discovery and write uses.
For a rule body change, check the authority of each dependent
request again. A reuse of the rule type alone cannot establish
that authority. The [effect example](../test/store/EffectStore.kiln)
and its [invalid change](../test/store/lost/EffectStore.kiln) test
the refusal and rollback. The [CLI gate](../test/cli.c) uses a
live module and its text export for the same file action. It
compares the closed database bytes across queries and builds.

The [compiler target](../test/s7/Compiler.kiln) stores a package
argument as tag 4 with its source location. The code store holds the
declaration. The action store uses the digest of the package bytes.
The [self-build check](../test/self.c) replays the code, exports it,
adds the export to a fresh database and replays it again. The plan
shows the qualified rule name after export. Both spellings give the
same action key. A plan and an impact query leave the database intact.

The [action store](RUN.md#state) uses separate files in the output
tree. A successful code check adds no action result. A restored
output changes no code hash. Use `--db DB` before `--root DIR` to
resolve stored imports in a build. Resolve and check all items
before opening DIR. The code store keeps its own transaction.

## Writes

Start one SQLite write transaction with `BEGIN IMMEDIATE` before
reading the source. Enable foreign keys. Parse and print each file,
resolve imports, then check the declarations. Include the whole text
of relative imports, also for a selection. A named import reads the
module as it stands in the transaction. It supplies no replacement
text. A second named import can see a [new member](../test/store/Extended.kiln)
from an intervening file import. A read-only check keeps the stored
module unchanged.

- `add` accepts new members and identical existing members. Use
  `update` to change content or live bindings. A member cannot
  change kind. A declaration needs its imports and earlier names
  in scope, just as in `check`.
- `update` replaces the supplied members. Keep omitted members,
  including their proofs. Follow live links in reverse from the
  supplied members, even for an unchanged hash. For several inputs,
  take the union of their previews. Include new obligations. Rebuild
  in dependency order. Check for cycles before commit.
  If a supplied item uses a stored member by name, first settle
  that member's live dependencies in the same update. Check the
  item against the resulting value. If the member fails, mark a
  dependent obligation as blocked. See the [mixed update](../test/store/Combined.kiln)
  and the [blocked test](../test/store/topBlocked.expected).
  A pin can use a version from the checked prefix even if the
  version needed this work. A later declaration cannot supply it.
- A known definition hash has a stored typing. For a new caller hash,
  compare its type hash, the body between reference slots and the
  type at every slot. Reuse the previous program with new links only
  if these agree and checking the body did not inspect global values.
  Evaluate the result with the new dependencies. A type change or a
  check that used a changed value needs a fresh judgement.
- Check every affected test, contract, law and prove item. Never replace this
  check with a typing hit. A failed member gives no usable value.
  Check independent obligations when a witness or test fails.
  Retain the first diagnostic. A parse or resolution fault can stop
  work before an obligation can run.
- Commit all eight tables together. On any failure roll back the
  transaction. This includes history and results. A read command
  does not change the store.

The `add` and `update` reply has `ok`, `checked`, `known`, `reused`,
`obligations` and `diagnostics`. The three numbers count successful
definition checks, exact hits and caller typings reused for a new
hash. They record work even on a rollback. Sort obligations by
qualified name. Each has `name`, `kind` and `ok`. A pass gives true,
a failure gives false and blocked work gives null. The array of
diagnostics has at most one entry. A successful rename reports
`{"ok":true,"rows":1}`.

See the [preview](../test/store/affected.expected), [successful
update](../test/store/stable.expected), [larger
preview](../test/store/full.expected) and [failed
proof](../test/store/broken.expected). In both updates two caller
typings survive. The second changes the value used in a proof and
fails. No candidate row survives that failure.

## Queries

A success gives `{"query":"FORM","rows":[...]}`. Each row is an
array of strings. Sort by the first field, except for history.
Use a full name or a unique short name for a name lookup.

| Form | Argument | Fields in each row |
| --- | --- | --- |
| name | NAME | Qualified name, current hash |
| hash | HASH | Kind, type hash, resolved item with final LF |
| refs | KEY | Direct dependency hash |
| callers | KEY | Direct caller hash |
| type | KEY | Type hash, resolved type |
| dependents | KEY | Transitive caller hash |
| find-by-signature | TYPE | Qualified definition name, current hash |
| history | NAME | Accepted hash in sequence order |
| affected | NAME | Qualified obligation name, kind |

The three hash traversals return distinct hashes. They include
historical and pinned versions. The affected preview follows only
current live links. Include the starting member if it is itself an
obligation. For a signature, pass a type hash as 64 hex digits or
give one Kiln type. Check its formation and use the same binder
and dependency rules as for a definition. Look up active definitions
by type hash. A query cannot create a definition.

## Export

Write one canonical `Module.kiln` per module. Emit the current names
of live targets, with qualified uses and relative selections. Keep
pin occurrences as hashes. If needed, write a helper file named
`KilnPins.kiln` with the pins and their dependencies in order.
Use a fresh suffix on a name conflict. Reuse an existing archive
only if its members, hashes and bindings match the whole closure.
The result gives `ok`, the number of stored `modules` and the number
of distinct versions in `pins`, including their dependencies.

Use a new directory or one with no files of those names. Never
overwrite a file. Check the bytes with the printer and recheck
the files without access to the source database. Compare hashes
and live targets. If the module graph or scope cannot preserve the
bindings, refuse the export. On failure try to remove only files
created by this export. The directory is outside the database
transaction.

Use `add` on the exported roots to restore current code. The pin
file then becomes a module. Export preserves code and bindings.
It drops old names, comments, source layout, history and prior
check results. Copy the closed database to keep all rows.

## Limits

The [syntax limits](SYNTAX.md#limits-and-results), [kernel
limits](KERNEL.md) and [finite limits](F1.md) still apply.

| Resource | Maximum |
| --- | --- |
| Different source files including the root | 32 |
| Imports across the input | 256 |
| Stored member numbers or members in one resolution | 4096 |
| Dependency slots per resolution | 65536 |
| Dependency height including a leaf | 128 |
| Search steps | 16777216 |
| Session allocation pool apart from the kernel | 128 MiB |
| Path for a relative import or export including its final zero | 4096 bytes |
| Checked program | 65536 objects and 4 MiB |
| Query result | 65536 rows and 4 MiB of field data |
| SQLite row or value | 8 MiB |

Use a 1500 ms SQLite busy timeout. Stop after 100000 progress
callbacks at intervals of 1000 SQLite instructions. These are work
limits. They do not promise a wall time for a filesystem operation.

## Refusals

| Code | Reason |
| --- | --- |
| IMPORT_ORDER | Import after a declaration |
| IMPORT_AMBIGUOUS | Conflicting bindings or a repeated selection |
| IMPORT_CYCLE | Cycle through imports or live dependencies |
| IMPORT_MISSING | Missing file, module, selection, qualified name or hash |
| IMPORT_LIMIT | Resolution, query or store work limit |
| TEST_FALSE | Test or Bool contract did not give true |
| CONTRACT_TYPE | Annotation gave neither Bool nor a path |
| STORE_NAME | Invalid module, member or full name |
| STORE_MISSING | Missing name or hash in a query or rename |
| STORE_CONFLICT | Conflicting add, changed kind or occupied rename target |
| STORE_AMBIGUOUS | Short store name with several matches |
| STORE_SIGNATURE | Invalid type in a signature query |
| STORE_INVALID | Invalid database, program or rejected database statement |
| EXPORT_UNSUPPORTED | The text view cannot preserve bindings |
| IO | File, lock, store or export access failed |

The [kernel](KERNEL.md) still reports type errors and bad witnesses.
Report source positions in the file that failed. For a downstream
item from the database, use its one resolved line from the hash
query. File and store errors without a source location use 0, 0.
Give the code, definition if known, position, message and hint.
Exit 0 means success. Exit 1 means a refusal. An IO or usage fault
exits 2. A usage error gives no JSON.

This store supports the finite kernel. It does not run a build.
See [the build guide](BUILD.md) for `plan` and [the project plan](PLAN.md)
for the S8, S9 and S12 proof gates. The [S8 commitment](PROOF.md)
and the [S9 proof](AIR.md) use separate binary frames.
No such frame enters a stored program, definition hash or caller key.
