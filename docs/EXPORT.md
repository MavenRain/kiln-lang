# Exports of a checked plan

Status: contract of slice S11. `--graph`, `--compdb`, `--ninja`, `--make` and `--nix` have code and expected bytes.

An export writes a checked plan in the format of a different build tool. It starts no action, opens no build
tree and starts no tool. A good run of an exported file is a native run of that tool on one host. It is not a
proof that the tool keeps the Kiln laws.

## Command form

The form is that of `--c99` in [the native runner](NATIVE.md):

    langc [--db DB] build FILE TARGET -o OUT --ninja
    langc [--db DB] build FILE TARGET -o OUT --make
    langc [--db DB] build FILE TARGET -o OUT --nix
    langc [--db DB] build FILE TARGET -o OUT --graph
    langc [--db DB] build FILE TARGET -o OUT --compdb

`langc export DIR` stays the store command of [the store](STORE.md). Its replies do not change.

## Replies and first error

A good export writes one line on stdout and exits 0:

    {"schema":"kiln-export-v1","format":"ninja"}

The first fault stops the command, in this order:

| Order | Fault | Reply | Exit |
| --- | --- | --- | --- |
| 1 | Wrong words | usage on stderr, empty stdout | 2 |
| 2 | Signal handler | the `Io` reply of `langc build` | 1 |
| 3 | FILE does not check | the check diagnostic | as `langc build` |
| 4 | TARGET is not a plan | the `PLAN_TARGET` reply of `langc build` | 1 |
| 5 | The format cannot express the plan | `EXPORT_UNSUPPORTED` | 1 |
| 6 | OUT cannot be written | `OUT_WRITE` | 1 |

    {"schema":"kiln-export-v1","error":"EXPORT_UNSUPPORTED","format":"make","reason":"many-outputs","action":0}
    {"schema":"kiln-export-v1","error":"OUT_WRITE","format":"make"}

`format` is the word of the command without the hyphens: `ninja`, `make`, `nix`, `graph` or `compdb`. These replies
write nothing on stderr. `action` is the number of the action in the export order. On faults 1 to 5 no file is
written, and an old OUT keeps its content. OUT is written to a temporary name, synchronized and renamed, as in
`langc build`. A text that does not fit the output buffer gives `OUT_WRITE` and exit 1, and no file is written.

## Refusals

The exporter examines the actions in export order. In one action it uses the order of this table.

| Reason | Formats | Cause |
| --- | --- | --- |
| `reserved-root` | Ninja, Make, Nix, compdb | A declared output has the root `.kiln`, in small or capital letters. The Kiln runner refuses it too. |
| `nondeterministic` | Ninja, Make, Nix | Kiln does not reuse the result of this tool. The three tools reuse it. |
| `pack` | Ninja, Make, Nix, compdb | The runner expands the package and writes a response file. |
| `discovery` | Ninja, Make, Nix | `kiln.deps` is not a depfile, and a candidate can be absent. |
| `many-outputs` | Make | POSIX make has no rule that makes two targets in one run. |

The JSON graph refuses no checked plan. Each row and format needs a fixture.

## Guarantees

`kept`: the exported file or its tool keeps the guarantee. `lost`: the header has a line for it.
`refused`: see the table above. `data`: the file shows the field, but it runs nothing.

| Guarantee of a Kiln run | Ninja | Make | Nix | Graph | Compdb |
| --- | --- | --- | --- | --- | --- |
| Declared inputs | kept | kept | kept | data | lost |
| Declared outputs | kept | kept, one | kept | data | lost |
| Refusal of undeclared writes | lost | lost | lost | lost | lost |
| Content keys | lost | lost | kept, store paths | lost | lost |
| New run after a changed command | kept, command log | lost | kept | data | lost |
| Early cutoff by content | kept, restat | lost | lost | lost | lost |
| Equal actions run one time | kept by the exporter | kept by the exporter | kept | data | lost |
| At most k actions | kept, pool | lost | lost | data | lost |
| `stop` and `keep-going` | tool option | tool option | tool option | lost | lost |
| Discovered inputs | refused | refused | refused | data | lost |
| Packages | refused | refused | refused | data | refused |
| Clean environment | kept | kept | kept | data | lost |
| Program name in argv[0] | lost | lost | lost | data | lost |
| Digest check of the tool | lost | lost | lost | data | lost |
| Time limit | lost | lost | lost | data | lost |
| Limits of the two streams | lost | lost | lost | data | lost |
| A failed action publishes nothing | lost | kept | kept | lost | lost |
| Atomic set of outputs | lost | kept, one | kept | lost | lost |
| Recovery from the journal | lost | lost | lost | lost | lost |

- `tool option`: the plan does not hold this policy. The default of each tool is to start no new action after
  a failure. `make s11-tools` checks this: two independent actions fail, one action can be active, and one starts.
- Make does not find equal actions. The exporter writes each different action one time.
- Nix does its own content identity. Its sandbox is off by default on macOS, so the header says that an
  undeclared read is possible there.

## Header

The header is the first text of the file. It has one line for the format, and one `lost` line for each lost
row, in the order of the table. Nix has one `note` line after the `lost` lines. Ninja, Make and Nix use `#`
comments. In the Makefile, `.POSIX:` is the first line that is not a comment.

The JSON graph has the same lines in a `lost` array for each format. JSON has no comments. Thus `--compdb`
writes two files: the JSON graph in `OUT.graph.json`, and OUT. Both texts are written and synchronized under
temporary names before the first rename. If one of them does not fit or cannot be written, no file changes. Then
`OUT.graph.json` is renamed, and then OUT. If only the rename of OUT fails, the new graph stays. Each of these
faults gives `OUT_WRITE`.

## Bytes

- Equal plans give equal bytes. The direct, imported and stored form of one plan can have different definition
  names. Thus the export contains no definition name.
- Actions have the names `a0` to `a7` in rank order, then in slot order. The label for all outputs is `all`.
- The text has no absolute path of the build tree, of FILE or of OUT, no time and no temporary name. It has the
  absolute paths of fixed system files, for example `/bin/rm`, `/usr/bin/env` and `/dev/null`. The JSON graph has the
  tool path of the plan, for example `/usr/bin/cc`.
- ASCII only. Each line ends with one line feed.
- A Kiln path has only letters, digits, `_`, `-`, `.` and `/`. The exporter puts `source/`, `output/` or `bin/`
  before it. Thus no path starts with a dash or a period, and each path is a portable POSIX target name.
- A literal or an environment value can have each printable ASCII character. The exporter quotes it first for the
  shell, then for the format.
- Shell: a word that is not empty and has only the safe characters of the section Stage command has no quotes. Each
  other word, and the empty word, goes in single quotes, with `'\''` for a quote.
- Format: `$$` for `$` in Ninja and Make. In a Nix string, a backslash goes before `\`, `"` and `$`.
- A value with a byte that is not printable ASCII is refused by the checker. The tests must show this.

## Actions

The arguments of a Kiln action are relative to its stage, for example `../../../../in/source/src/a.c`. A tool
can put this text in its output. Thus an exported action makes the same stage below `.kiln-export/aN`:

1. Remove `.kiln-export/aN` and make its `in`, `out` and `wd` folders.
2. Copy each declared input to `in` with mode 0400.
3. Go to the working folder in `wd`. Start the tool with `env -i`, the declared environment, the same
   arguments and an empty stdin.
4. After exit 0, move each declared output from `out` to `output/ROOT/PATH`. A missing output is a failure. An old
   folder with the name of an output is a failure too.

For Ninja and Make, step 4 keeps the old file if its bytes are equal. In Ninja the rule has `restat = 1`.
Make also gives the old file a new time. Keep the stage and the outputs on the same file system so each move
is a rename.
The tool file `bin/PATH` is also an input of the action. In Ninja it is an implicit input, after ` | `.
Use a tree with `source` and `bin` in the layout of [the runner](RUN.md), without `output/.kiln`. Do not run an
export in the tree of a Kiln run.

In Nix each action is one derivation. Its inputs are store files with the fixed name `kiln-input`, and its
outputs are `o0` to `o7`. Thus the name rules of the store do not limit a Kiln path. The builder is `/bin/sh`,
and it uses `/bin/mkdir`, `/bin/cp`, `/bin/chmod` and `/usr/bin/env` of the host. If a sandbox hides them, the
build fails.

## Stage command

A stage command is one line of POSIX sh text. It does steps 1 to 4 of the section Actions for one action. It
starts in the build tree, and each path of the plan in it is relative. Only `/dev/null` and the fixed system
programs, such as `/bin/rm`, have absolute paths. Ninja and Make differ only in the last part.

The text uses these names:

- `S` is `.kiln-export/aN`, with the name of the action.
- `F` is a location with its role: `source/PATH` or `output/PATH`.
- The inputs are the locations of the `read` arguments, in argument order. A location that occurs again is one
  input, at its first position.
- The outputs are the declared outputs, in the order of the plan. This can be different from the argument order.
- `W` is `wd/F` for the location `F` of the working folder, for example `wd/output/work/main`.
- `UP` is the text `../` one time for each component of `W`. For the example it is `../../../../`. It goes from
  the working folder to `S`.
- `DIR(F)` is `F` without its last `/` and the text after that.

The command has these parts in this order. The text ` && ` is between two parts. One space is between two words.

1. `/bin/rm -rf S`
2. `(umask 077 && /bin/mkdir -p FOLDERS)`
3. For each input: `/bin/cp F S/in/F && /bin/chmod 0400 S/in/F`
4. `(cd ./S/W && exec /usr/bin/env -i WORDS </dev/null)`
5. For each output: `test -f S/out/F`
6. For each output: `test ! -d F`
7. `/bin/mkdir -p PARENTS`
8. For each output, compare the staged file with the old file. The Ninja command is
   `if ! /usr/bin/cmp -s S/out/F F; then /usr/bin/touch -r S/in S/out/F && /bin/mv -f S/out/F F; fi`.
   For equal files Make runs `/usr/bin/touch -r S/in F` in an `else` branch.

Part 5 is complete for all outputs before part 6 starts, and part 6 is complete for all outputs before part 7 starts.
Thus the action fails and publishes nothing if an output is missing, or if an old folder has the name of an output.
Without part 6, `/bin/mv` puts the new file into that folder. Part 8 sets the time of a changed file before
moving it. In Ninja the moves of two or more outputs are separate. If a later move fails, an earlier output
can already have changed. There is no rollback. A tool that exits with an error never reaches part 8.

`FOLDERS` has these words in this order: `S/in`, `S/out`, `S/W`, then `S/in/DIR(F)` for each input, then
`S/out/DIR(F)` for each output. `PARENTS` has `DIR(F)` for each output. In each list, a word that is equal to an
earlier word of the list is left out.

`WORDS` has these words in this order:

1. For each environment entry, in the order of the plan: `NAME=VALUE`.
2. The tool: the text `UP`, then `../../bin`, then the tool path. With the example folder, `/usr/bin/cc` is
   `../../../../../../bin/usr/bin/cc`.
3. For each argument, in the order of the plan: a `literal` is its text. A `read` is `UP`, then `in/F`. A `write`
   is `UP`, then `out/F`. Thus the arguments are equal to those of the runner.

Quote each complete word of `WORDS` in this way. A word that is not empty and has only letters, digits and the
characters `_`, `-`, `.`, `/`, `+`, `=`, `:`, `,`, `@` and `%` stays as it is. Each other word, and the empty
word, goes in single quotes, with `'\''` for each single quote in it. The other words of the command are fixed
text or Kiln paths, and they need no quotes.

For example, the entry `TEXT` with the value `it's` is the word `'TEXT=it'\''s'`. The literal `$HOME` is `'$HOME'`,
and the literal `-o` is `-o`.

- `umask 077` gives the stage folders mode 0700, as in the runner. It has no effect after the parenthesis, so the
  tool gets the mask of the build tool.
- The `./` after `cd` prevents a search in the folders of `CDPATH`.

The stage command is different from the runner in these points, together with the `lost` rows:

- The stage is `.kiln-export/aN` and not `output/.kiln/work.N`. A tool can see this in the absolute path of its
  working folder.
- The tool starts from a relative path, and `argv[0]` has that path.
- `/usr/bin/env` can start a tool file that has no known format as a shell script. The runner refuses this file.
- On macOS, `/bin/cp` also copies the extended attributes of an input. The runner copies only the bytes.
- The command follows a symbolic link in the build tree. An output that is a symbolic link to a file, or that has
  a second hard link, passes `test -f`. The runner refuses these files.
- The command does not compare the inputs again after the tool stops.
- A published output keeps the mode that the tool gave to it. The runner gives it mode 0600.
- The stage stays after the action. The next start of the action removes it.

## Ninja

The file has these lines in this order. There is no empty line and no space at the end of a line. The indent is two
spaces.

    # kiln-export-v1 ninja
    # lost: TEXT
    ninja_required_version = 1.13
    builddir = .kiln-export
    pool kiln
      depth = K
    rule kiln
      command = $cmd
      description = $name
      pool = kiln
      restat = 1
    build OUTPUTS: kiln INPUTS | TOOL
      name = aN
      cmd = COMMAND
    build all: phony ALL
    default all

- There is one `# lost: TEXT` line for each string of `lost.ninja` in the JSON graph, with the same text and order.
- `K` is `workers` of the plan, in decimal. It is not the worker number of `capacity`.
- The three lines from `build OUTPUTS` to `cmd` occur one time for each different action, in export order.
- `OUTPUTS` has `output/PATH` for each declared output, in the order of the plan.
- `INPUTS` has `source/PATH` or `output/PATH` for each input, in the order of the stage command.
- `TOOL` is `bin`, then the tool path: `bin/usr/bin/cc`. The bar makes it an implicit input of Ninja: a new tool file
  starts the action again.
- One space is between two words. With no input, the line is `build OUTPUTS: kiln | TOOL`, with one space on each
  side of the bar.
- `COMMAND` is the stage command. After the quotes of the shell, each `$` becomes `$$`. No other character changes.
  Ninja expands the text one time.
- `ALL` has the outputs of each action, in export order. In one action they have the order of the plan.
- A Kiln path has no character that needs an escape in a Ninja path.

A graph with no action has the same lines from the header to `restat = 1`. Then it has these two lines. There is no
space after `phony`:

    build all: phony
    default all

- Ninja counts a command that exits 0 as good, also if an output is missing. The `test -f` parts find this fault.
- Ninja compares file times, and it does not examine the file type. If a folder replaces an output after a good run,
  Ninja can say that there is no work. The `test ! -d` parts find this folder when the action starts again.
- The rule has `restat = 1`. Equal bytes keep the old file and time, so Ninja can skip actions that use only
  such files. Different bytes get the time of the new `S/in` folder, even if the tool always sets a fixed
  output time. As with any file time comparison, changes within one clock tick can go unseen.
- Ninja gives one pipe for stdout and stderr. The runner gives two.
- Ninja writes its command log below `.kiln-export`. If this folder is removed, all actions run again.

## Makefile

The file has these lines in this order. There is no empty line and no space at the end of a line. `<TAB>` is one tab
character.

    # kiln-export-v1 make
    # lost: TEXT
    .POSIX:
    .SUFFIXES:
    .PHONY: all
    all: ALL
    OUTPUT: INPUTS TOOL
    <TAB>COMMAND

- There is one `# lost: TEXT` line for each string of `lost.make` in the JSON graph, with the same text and order.
- `ALL` has the output of each action, in export order. `all` is the first target, so make uses it by default.
- The last two lines occur one time for each different action, in export order.
- `OUTPUT` is `output/PATH` for the declared output. An action with more outputs is refused (`many-outputs`).
- `INPUTS` and `TOOL` have the same words as in the Ninja file. One space is between two words, and there is no bar.
  With no input, the line is `OUTPUT: TOOL`.
- `COMMAND` is the stage command with the Make branch for equal bytes in part 8. After the quotes of the shell,
  each `$` becomes `$$`. No other character changes. Make expands the text one time.
- A Kiln path has no character that needs an escape in a Makefile.

A graph with no action has the same lines from the header to `.PHONY: all`. Then it has the one line `all:`. There
is no space after the colon.

Make compares only file times. If an old output with equal bytes kept its old time, the changed input would stay
newer and each later run would start the action again. Both branches give the output the time of the folder `S/in`.

- Part 2 of the stage command makes `S/in` before part 3 copies the first input. If an input changes during the
  action, it is newer than the output. Thus the next run starts the action again, and the old output does not count
  as new.
- The time that the tool gives to its output has no effect.
- After a good run, a second run without a change starts no action. An exception is an input with a time in the
  future: its action starts at each run until that time.
- An output with equal bytes also gets a new time. Thus the actions that use it start again. This is the `lost` row
  for early cutoff.
- The file uses no stamp files. If a stamp is the target, make does not see that the output is absent.
- If the tool or a check fails, the old output keeps its old time, so the next run starts the action again. For this
  reason the file does not have `.DELETE_ON_ERROR` of GNU Make.
- Make does not see an input that has new bytes and an old time, for example after `cp -p`. This is a part of the
  `lost` row for content keys. A make that compares whole seconds can miss a change in the second of the start.
- Make does not compare commands. After a new export, remove the folder `output` of the build tree.

Start the file in the build tree with `make -r -f OUT`:

- `-r` turns off all built-in rules. `.SUFFIXES:` turns off only the suffix rules. GNU Make also has built-in pattern
  rules. Without `-r`, such a rule can write a file in `source`, for example `a.c` from `a.w` and `a.ch`.
- Without `-j`, make starts one action at a time. `-j N` keeps the limit of the plan if `N` is not more than
  `workers` of the JSON graph.
- A file with the name `all` has no effect. `.PHONY` tells make not to examine it. A make that does not know `.PHONY`
  still examines each output, because the outputs are inputs of `all`.
- Make reads options and macros from `MAKEFLAGS` as from the command line. Do not use `-t`: it gives an old output a
  new time and starts no action. Do not use `-i`: make then exits 0 after a failure. GNU Make also reads `MAKEFILES`
  and `VPATH`. Do not set them.
- `SHELL` in the environment has no effect, because POSIX make ignores it. The file does not set the macro. A macro
  `SHELL=VALUE` on the command line or in `MAKEFLAGS` changes the shell. Do not use it.
- Each path starts at the folder of the run, not at the folder of the Makefile. In a different folder, make finds no
  rule for the first input or tool that is absent, and it fails.
- Make writes each command on stdout before it starts the command.
- A line can be longer than `LINE_MAX`. GNU Make accepts it. A different make can refuse it.

## Nix

The file has these lines in this order. There is no empty line and no space at the end of a line. The comment lines,
`let`, `in` and the last line have no indent. The other lines have an indent of two or four spaces.

    # kiln-export-v1 nix
    # lost: TEXT
    # note: if the Nix sandbox is off, an action can read undeclared files
    let
      input = path: builtins.path { inherit path; name = "kiln-input"; };
      aN = derivation {
        name = "aN";
        system = builtins.currentSystem;
        builder = "/bin/sh";
        args = [ "-c" "COMMAND" ];
        outputs = [ OUTPUTS ];
        tool = input ./TOOL;
        iM = INPUT;
      };
    in
    { all = [ ALL ]; }

- There is one `# lost: TEXT` line for each string of `lost.nix` in the JSON graph, with the same text and order. The
  `note` line comes after them, also for a graph with no action.
- The lines from `aN = derivation {` to `};` occur one time for each different action, in export order.
- `OUTPUTS` has `"o0"`, `"o1"` and so on, one for each declared output, in the order of the plan.
- `TOOL` is `bin`, then the tool path: `./bin/usr/bin/cc`.
- There is one `iM` line for each input, in the order of the stage command. `M` starts at 0. With no input, there is no
  `iM` line. For a source, `INPUT` is `input ./source/PATH`. For an output, `INPUT` is `aP.oQ`: `aP` is the action that
  makes it, and `Q` is its position in the outputs of `aP`.
- `ALL` has `aN.oM` for each output of each action, in export order. In one action they have the order of the plan.
- One space is between two words. A graph with no action has no derivation, and its last line is `{ all = [ ]; }`.

`COMMAND` has these parts in this order. The text ` && ` is between two parts. `S`, `F`, `W` and `FOLDERS` have the
same text as in the section Stage command.

1. `(umask 077 && /bin/mkdir -p FOLDERS)`
2. For each input: `/bin/cp "$iM" S/in/F && /bin/chmod 0400 S/in/F`
3. `(cd ./S/W && exec /usr/bin/env -i WORDS </dev/null)`
4. For each output: `test -f S/out/F`
5. For each output: `/bin/cp S/out/F "$oM"`

Part 4 is complete for all outputs before part 5 starts. `WORDS` is the same as in the stage command, but the tool is
the word `"$tool"`, with no other quotes. After the quotes of the shell, a backslash goes before each `\`, `"` and `$`
of the complete `COMMAND`. Thus the file has `\"$iM\"` with a backslash before the `$` too. No other character changes.

- Nix starts each action in a new empty folder. Thus parts 1, 6, 7 and 8 of the stage command are not necessary.
- A path in the file starts at the folder of the file. Thus OUT must be at the top of the build tree.
- Start the file with `nix-build OUT -A all --no-out-link`. It writes one store path for each output, in the order of
  `ALL`. Nix writes nothing in the folder `output` of the build tree.
- Nix copies each input and the tool to its store. Each user of the host can read the store. Do not export a plan
  that has a secret input.
- The store path of an input comes from its bytes and its execute permission. A new time alone starts no action.
- The store path of an output comes from the action and not from the bytes of the output. Thus a changed input starts
  all later actions, also if an output has equal bytes. This is the `lost` row for early cutoff.
- The names `iM`, `oM` and `tool` are in the environment of the shell only. `env -i` removes them.

## JSON graph

The file has these lines. Each action has one line. There is no space outside a string.

    {"schema":"kiln-graph-v1",
    "lost":{
    "ninja":[LOST],
    "make":[LOST],
    "nix":[LOST],
    "graph":[LOST],
    "compdb":[LOST]},
    "capacity":{"rules":4,"workers":2},"workers":2,
    "slots":["a0","a1"],
    "unlisted":["a1"],
    "actions":[
    ACTION,
    ACTION
    ]}

- `LOST` has one string for each `lost` row of the format, in the order of the table. The string is the text of the
  row in lower case, without the marks for code: `"refusal of undeclared writes"`, `"stop and keep-going"`,
  `"program name in argv[0]"`.
- `slots` has one name for each slot of the graph, in slot order. Equal actions have the same name.
- `unlisted` has the actions that the compile database does not list, in export order.
- A graph with no action has the line `"actions":[` and then the line `]}`.

An `ACTION` has these fields in this order. The line is divided here only for the text:

    {"name":"a0","rank":0,"needs":[],"tool":"/usr/bin/cc","digest":"HEX","deterministic":true,
    "cwd":{"role":"output","path":"work/main"},"seconds":10,"stdout_cap":4096,"stderr_cap":4096,
    "env":[["LC_ALL","C"]],
    "args":[{"kind":"literal","text":"-c"},{"kind":"read","role":"source","path":"src/a.c"}],
    "outputs":[{"role":"output","path":"obj/a.o"}]}

`needs` has the name of each producer one time, in export order. `outputs` has the order of the plan. `kind` is
`literal`, `read`, `write`, `discover` or `pack`. A literal has `text`; each other kind has `role` and `path`. `role`
is `source` or `output`. In a string, a backslash goes before `"` and `\`. No other character is escaped.

## Compile database

The checked plan has no `compile` observation. Thus the words of the command select an action: it is listed if it
has the literal argument `-c` and exactly one argument of the kind `read` that ends in `.c`. A read argument with a
different end, such as a header, does not change this. The JSON graph names each action that is not listed. It uses
only this rule, also for a plan that the compile database refuses.

An entry has `directory` (`.`), `file` and `arguments`. It has `output` only if the action has exactly one output.
An argument of the kind `read`, `write` or `discover` is `source/PATH` or `output/PATH`. A literal is its text. The
strings have the same escapes as those of the JSON graph.
Paths are relative to the build tree, so OUT must be at the top of that tree. The arguments are not the stage
arguments. The file has one line for each entry, in export order. There is no space outside a string. The line of
the entry is divided here only for the text:

    [
    {"directory":".","file":"source/src/a.c",
    "arguments":["bin/usr/bin/cc","-c","source/src/a.c"],"output":"output/obj/a.o"}
    ]

A comma follows each entry but the last. No compile action gives the one line `[]`.

## Checks without a run

The JSON graph and the compile database are not builds. Their checks are:

1. Exact bytes from a hand-written file.
2. A strict JSON reader in test/s11 that shares no code with the exporter. It compares each field with the
   plan: role, path, argument kind, environment, limits, order and edges.
3. For the compile database, one start of each entry in its `directory`. It must exit 0 and make its output.
   This shows that the entry is a correct command. It does not compare the object with the native runner.
   `make compdb-test` does this check.

## Tests

`make export-test TCC=tcc S6_WORK=DIR` tests the bytes, the replies and the refusals. It starts only `langc`.
`make compdb-test` with the same arguments starts each entry of a compile database one time. The two targets are a
part of `s11-check`, and `make check` runs that gate.

`make s11-tools` runs the exports in their real tools and compares each output with the native runner. It also edits
an input and runs again. Give the absolute path of each tool. A tool without a path is left out:

    make s11-tools TCC=tcc S6_WORK=DIR S11_NINJA=/opt/homebrew/bin/ninja S11_GMAKE=/opt/homebrew/bin/gmake \
        S11_MAKE=/usr/bin/make S11_NIX=/nix/var/nix/profiles/default/bin/nix-build

DIR must exist. Use one job for Nix on a small host; the test does this. Nix keeps the results in its store after
the test. On 2026-12-23 these runs passed on macOS arm64 with Ninja 1.13.2, GNU Make 4.4.1, make 3.81 and Nix
2.34.4. There is no run on Linux.

The byte tests export a stored module with `--db` over an old OUT in all five formats. They also check both
rename failures for `--compdb`. The diamond in `s11-tools` reads the same input twice in one action, including
in Nix. The graph checker rejects an action with no declared output before export. The tests do not cover
text too large for the output buffer.
