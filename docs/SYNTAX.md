# Kiln syntax (through S9)

The [S8 proof component](PROOF.md) adds no syntax. The
[S9 declaration](AIR.md) uses the keyword `prove`.

A file is a list of imports and declarations. White space has no
meaning between tokens. A new item starts with its own keyword. The
parser reads the entire file. It does not load imports or check types.

## Tokens

Use ASCII. A space, tab, CR, LF or CRLF separates tokens. Lines and
columns start at 1. Count a tab as one byte and CRLF as one line break.
Outside a string, `--` starts a comment. It ends at a line break or the
end of the file. A comment can contain tabs and printable ASCII.

| Token | Spelling |
| --- | --- |
| NAME | A letter or underscore followed by letters, digits, underscores or single quotes. Case matters. |
| QUALIFIED | Two or more names joined by single dots with no spaces, as in `cc.compile`. |
| NUM | One or more decimal digits. |
| STRING | Double quotes around printable ASCII. Escape a quote, a backslash, LF, CR or tab with `\"`, `\\`, `\n`, `\r` or `\t`. |
| HASH | `#` and exactly 64 hex digits. Upper and lower case are valid. |
| Punctuation | `(` `)` `{` `}` `,` `:` `:=` `->` `=>` `=` |
| Item keywords | `import` `as` `def` `law` `test` `contract` `tool` `rule` `target` `prove` |
| Term keywords | `fun` `let` `in` `Type` `Fin` `Path` `PathP` `I` `meet` `join` `refl` `line` `at` `transport` `hcomp` `quot` `cell` `cocell` `by` |
| Finite syntax | `monoid` `present` `gen` `see` `push` `observe` `select` |

Match a whole word before testing it as a keyword. Keywords
cannot serve as names. Only the full word is checked in a dotted
name. Separate a number or hash from a following name with white space
or punctuation. A string may be empty. An import path must have content.
Checking, planning and store commands resolve [imports](STORE.md#imports).
Formatting a file does not require its dependencies.

## Grammar

Quotes mark literal tokens. Brackets mark an option. Braces mark zero
or more copies. A vertical bar separates choices.

```text
file        = { import }, { item }, EOF ;
import      = "import", ( STRING, [ selection ] | reference
                         | HASH, "as", NAME ) ;
selection   = "(", NAME, { ",", NAME }, ")" ;
reference   = NAME | QUALIFIED ;
item        = ( "def" | "law" | "contract" | "tool" | "rule" | "target" | "prove" ),
              NAME, ":", term, ":=", term
            | "test", NAME, ":=", term ;
term        = ( "fun" | "line" ), binder, "=>", term
            | "let", NAME, ":", term, ":=", term, "in", term
            | binder, "->", term
            | application, [ "->", term ] ;
binder      = "(", NAME, ":", term, ")" ;
application = head, { atom } ;
head        = atom | "Type", NUM | "Fin", NUM
            | ( "Path" | "PathP" ), atom, atom, atom
            | ( "meet" | "join" | "at" ), atom, atom
            | "transport", atom, atom, atom, atom
            | "hcomp", atom, atom, "{", [ face, { ",", face } ], "}"
            | "monoid", NUM, NUM, NUM, numbers
            | ( "present" | "quot" ), "(", signature, ")", "by", atom
            | "quot", atom
            | "push", NAME, atom, atom
            | "observe", atom, "{", [ query, { ",", query } ], "}"
            | "select", atom, "{", [ term, { ",", term } ], "}" ;
face        = ( reference | HASH | NUM ), "=", NUM, "=>", term ;
atom        = reference | NUM | STRING | HASH | "Type" | "I" | "refl"
            | "(", term, ")" ;
signature   = "cell", "{", [ cellfield, { ",", cellfield } ], "}"
            | "cocell", "{", [ cofield, { ",", cofield } ], "}" ;
cellfield   = NAME, ":", term, [ ":=", "gen", numbers ] ;
cofield     = NAME, ":", term, [ ":=", "see", answers ] ;
numbers     = "{", [ NUM, { ",", NUM } ], "}" ;
answers     = "{", [ answer, { ",", answer } ], "}" ;
answer      = NUM, "->", NUM ;
query       = NAME, atom ;
```

A cocell field must have an outer arrow, as in `read : A -> B`.
The parser still accepts a field without a table. The kernel requires
a table for every field. A field name after `push` or inside an
observation belongs to its signature. It does not bind a local name.
Application groups to the left and binds more tightly than an arrow.
An arrow groups to the right. The body of a binder extends as far to
the right as it can. Use parentheses to put a compound term in an atom
position, as in `Path (Fin 2) 0 0`. At the head of an application,
`Type` takes the next numeral as its level. Elsewhere it is an atom.
`Type` is level zero. Write `(Type 1)` to pass level one as an argument.

`I` is the interval. Its ends are `0` and `1`. Use `meet i j` and
`join i j`. A path has a type and two ends. For a dependent path give
the family, as in `PathP (fun (i : I) => Fin 2) 0 0`. A quotation of a
definition by hash takes the full hash. `Loc r`, `Rule`, `Graph n k`,
`RuleSet n` and `Trace n inputs` use ordinary names and application.

A `tool` checks at Tool and a `rule` at Rule. Both `target` and
`prove` check at Graph n k.
Each uses the same layout as a definition. The item kind remains in
the printed text. Use `graph workers rules` with a list of rule names
or hashes. A name in the prelude can be hidden by a binding. A string
can supply a literal argument of a build operation. There is no
general string type. See [build syntax and bounds](BUILD.md#items-and-values).

For example, `prove emptyPlan : Graph 0 1 := graph 1 nil` declares
an empty circuit. A declaration still needs the kernel check.
The name selects a circuit for the [host command](AIR.md#local-streams).
Only a `target` can select a static plan or file build.

The two incomplete inputs [prove](../test/s1/prove.bad) and
[late-reserved](../test/s2/late-reserved.bad) still fail. Through
S8 the error was `NOT_YET`, with no definition, at 1:1 and 2:1
respectively. The message was `reserved item` and the hint was
`prove arrives in S9; see docs/PLAN.md`. Now both give `PARSE_EXPECT`
for `plan` at end of input, 2:1 and 3:1. The message is `expected :`
and the hint is `give a type after the name`. Both versions count
zero typed items. The parsed counts stay 0 and 1 respectively.

Use `line (i : I) => u` to give a path and `at p i` to use it.
Write `transport F r s x` to move x from F r to F s. For homogeneous
composition, write `hcomp I 0 {i = 1 => fun (t : I) => t}`. The
[kernel rules](KERNEL.md) give the finite fragment and the checks.
Use `let x : A := u in v` for a local definition. Local definitions
and lines extend to the right like functions.

## Finite forms

The [F1 guide](F1.md) gives the rules and limits. Write the table
size, unit and depth in that order. Give a cell image for each
argument. For a cocell give an answer and successor for each state
and argument. Use `present` for a code and `quot` for its type.

```text
def M : Monoid := monoid 2 0 1 {0, 1, 1, 0}
def P : Presentation := present (cell {put : Fin 2 := gen {0, 1}}) by M
def X : Type := quot P
def a : X := push put 1 (nilCell X)
def Y : Type := quot (cocell {look : Fin 1 -> Fin 2 := see {0 -> 1, 1 -> 0}}) by M
law both : Path (Prod (carrier M) (Fin 2)) (pair (fold a) (observe (unfold Y 1) {look 0})) (pair 1 1) := refl
```

The following prelude names use ordinary application. Local and
earlier file definitions take precedence. Supply all arguments
together. Use a lambda to pass an operation to a function. Use
decimal literals for capacities. The parser still requires the
literal directly after `Fin`. Other capacities are checked by F1.

| Use | Forms |
| --- | --- |
| Codes | `Presentation`, `Monoid`, `describe Q`, `monoidOf P` |
| Monoids | `carrier M`, `oneOf M`, `times M x y`, `Tw M`, `act M c x` |
| Histories | `nilCell Q`, `append h k`, `fold h` |
| Behaviours | `unfold Q s` |
| Counts | `classes Q`, `digits (classes Q)` |
| Data | `Unit`, `Bool`, `Sum A B`, `Prod A B`, `Option A`, `List n A`, `Bytes n`, `Word256`, `Map K V` |
| Labels | `unit`, `false`, `true`, `inl x`, `inr y`, `pair x y`, `none`, `some x`, `nil`, `cons x xs`, `blank` |
| Operations | `first p`, `second p`, `put k v m`, `get k m`, `isSome v` |
| Action keys | `RuleSet n`, `member s k`, `Trace n inputs`, `before h k` |
| File keys | `ActionKey`, `actionKey d` |
| Effects | `Act A`, `FsErr`, `FileName`, `Result E A`, `Capped E A`, `ProcResult n m` |
| Access | `discoverArg l`, `packArg l`, `read r l cap`, `fileDigest r l`, `list r l cap`, `write r l bytes`, `remove r l`, `spawn r` |
| File errors | `NotFound`, `NotPermitted`, `NotDirectory`, `NoSpace`, `Io`, `OutsideRoot` |
| Process data | `ExitCode`, `exitCode n`, `SignalNo`, `signalNo n`, `ProcArm`, `procArm p`, `procValue p` |
| Process cases | `Exited`, `Signalled`, `SpawnFault`, `TimedOut`, `OutputOver` |
| Process results | `exited c out err`, `signalled n out err`, `spawnFault e`, `timedOut out err`, `outputOver` |

The [file operations](RUN.md) use ordinary application. Use the
expected result type to supply both stream bounds. Keep `digest hex`
for a value. A checked effect carries its authority in the rule r.
Use `select` on a file error or process case in table order. See
[the case laws](../test/s6/Arms.kiln). No new item or token is needed.

Use `packArg l` for one [source package](WORKERS.md#a-response-file-for-a-compiler).
Give a source location. A command can have one such argument. The
package uses one read and one argument slot. Use the ordinary list
and application forms. The command still has at most 16 arguments.

## Canonical text

- Write one item per line, with LF and no blank lines. An empty file
  prints no bytes. End each nonempty line with LF.
- A comment belongs to the next item that starts after it. Print it on
  its own line before that item. Keep the order and text from `--` on,
  except for final spaces and tabs. Keep comments after the last item
  at the end. This applies to comments inside an item too.
- Use one space between words, between an argument and the previous
  term, before a selection, and on each side of `:`, `:=`, `->` and
  `=>`. Put one space on each side of `=` and one after a comma.
  Write `cell {a : A, b : B}`. Give each map in braces after
  `gen` or `see`. Print each answer as `b -> s`. Write
  `observe v {step x, look y}` and `select k {a, b}`.
  Do not put spaces just inside parentheses or braces.
- Remove redundant parentheses. Keep binders, selections and quotient
  signatures. Group an arrow on the left of another arrow. Group a
  compound argument or a function binder used as a head. Keep the
  parentheses in `(Type) 1` so that application stays distinct from
  a universe level.
- Drop leading decimal zeros, keeping one zero for zero. Print `Type 0`
  as `Type`. Write hashes in lower case. Keep string bytes and escapes.

## Limits and results

The input and its canonical text each fit in 1,048,576 bytes. Each
name fits in 255 bytes including dots. A file has 65,536 arena slots
for items, terms, list nodes, fields and comments. A file over a limit
gives `LIMIT_SIZE`. At most 128 calls to the term parser can be active
at once. A deeper term gives `PARSE_DEPTH`. The parentheses in the
head `(Type)` before a number mark application and do not add a level.
Lists use loops.

`langc fmt FILE` prints the text. `langc fmt --check FILE` writes no
text and gives `FMT_DIFF` on a difference. Both refuse invalid syntax.
`langc check --json FILE` writes one `kiln-check-v1` line. It counts
complete items, including imports, in `counts.parsed`. A file with no
items passes. Resolve imports first. Check declarations in order.
The [store guide](STORE.md) gives the rules for the checked prefix,
tests, contracts and circuits. A syntax fault takes precedence.
A diagnostic gives the code, definition name when
known, line, column, message and hint. A file fault has position 0, 0.

Exit 0 means success. Exit 1 means a refusal. Exit 2 means a file
fault or a usage error. A usage error writes no JSON.
