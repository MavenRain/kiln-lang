# Native runners (S10)

Status: the command `langc build FILE TARGET -o OUT` and the native
runner are implemented in this slice. On 2026-12-23 `s10-check` and
`s10-sweep` passed on macOS arm64 with TinyCC. This guide claims no
Linux run and no release. Linux x86_64 and Linux aarch64 are not
tested.

A proof, a checked program, a model comparison, a native run, a run in
a VM and a cross build are different claims. This guide describes the
code. Section 9 lists the evidence that is missing.

## 1. Commands

    langc [--db DB] build FILE TARGET -o OUT [--tcc PATH]
    langc [--db DB] build FILE TARGET -o OUT --c99

The first form writes a native runner to OUT. The second form writes
the C99 source of the same runner to OUT and starts no compiler.

Spelling:

- The order of the words is fixed. An option before `-o` is a usage
  error.
- FILE, TARGET, OUT and PATH are not empty. FILE, TARGET and OUT do not
  start with `--`.
- PATH can start with `--`. Thus `--tcc --c99` looks for a program with
  the name `--c99`.
- Each other spelling gives the usual usage reply on stderr and exit 2.
  That usage text does not name `build`.
- `langc --root DIR build ... FILE TARGET` is a different command. It
  does not change.

Check of the program:

- langc checks the whole FILE and resolves TARGET first, as `plan`
  does.
- On a refusal langc starts no compiler and writes no OUT.
- `langc build` starts no action of the plan and opens no build tree.

Selection of the compiler:

- The default compiler name is `tcc`. `--tcc PATH` selects a different
  TinyCC program.
- A value with `/` is a path. A relative path counts from the start
  directory. langc does not resolve links in the path.
- langc looks for a value without `/` in the entries of the PATH
  variable. The first entry with a regular file that this user can
  execute wins.
- A relative or empty PATH entry counts from the start directory.
- Without a PATH variable there is no match.
- If the match cannot start, langc does not try the next entry.

Start of the compiler:

- langc starts the compiler directly, without a shell. The compiler is
  the only child process of `langc build`.
- The arguments are exactly these. BASENAME is the last part of OUT:

      COMPILER -std=c99 -Wall -Werror kiln-native.c -o out/BASENAME

- argv[0] of the compiler is the absolute path that langc starts.
- The current directory of the compiler is the work directory.
- stdin of the compiler is `/dev/null`. stdout of the compiler goes to
  the stderr of langc. stderr of the compiler does not change.
- The environment of langc goes to the compiler without change.
- The compiler has its own process group.

Work directory and OUT:

- langc makes a new work directory next to OUT. Its name is `.kiln-`
  and six more characters. It has a subdirectory `out`.
- The source file is always `kiln-native.c` in the work directory. With
  `--c99` the source file is `out/BASENAME`.
- langc renames `out/BASENAME` to OUT only after each step before it
  succeeds. Until then an old OUT keeps its content.
- langc removes the work directory after a success, after a fault and
  after an interrupt.
- If OUT is a link, the new file replaces the link. The target of the
  link does not change.
- If OUT is a directory, the rename fails. The reply is OUT_WRITE and
  the directory does not change.
- If OUT ends in `/`, or its last part is `.` or `..`, langc makes no
  work directory. The reply is OUT_WRITE.
- OUT can be the same file as FILE. A success then replaces FILE.
- The compiler sets the mode of a runner. langc does not change it. A
  C99 source has mode 0666 without the umask bits.

Replies. A success prints one line on stdout:

    {"schema":"kiln-native-v1","target":"NAME","form":"runner"}
    {"schema":"kiln-native-v1","target":"NAME","form":"c99"}

The reply has no OUT, FILE, compiler path or time. A fault also prints
one line on stdout:

    {"schema":"kiln-native-v1","error":"COMPILER_START"}
    {"schema":"kiln-native-v1","error":"OUT_WRITE"}
    {"schema":"kiln-native-v1","error":"COMPILER_EXIT"}

| Error | Cause |
|---|---|
| COMPILER_START | The compiler is not found, is not executable or cannot start. |
| OUT_WRITE | langc cannot make the work directory, write the source or rename the result to OUT. |
| COMPILER_EXIT | The compiler ends with a signal or with an exit code that is not 0. |

- langc writes nothing on stderr for these faults. The text of the
  compiler can be there.
- If the compiler exits with 0 but makes no file, the rename fails and
  the reply is OUT_WRITE.

| Exit | Meaning |
|---|---|
| 0 | OUT is complete. |
| 1 | The check refuses FILE or TARGET, or a different step has a fault. |
| 2 | The spelling is wrong, FILE cannot be read or stdout cannot be written. |
| 130 | SIGINT stopped the command. |

Interrupt:

- On SIGINT langc stops the compiler and its process group. It removes
  the work directory, does not change OUT and prints no
  `kiln-native-v1` line. The exit is 130.
- An interrupt does not stop the check of FILE. If the check then
  refuses FILE, langc still prints the check reply. The exit is still
  130.
- langc tests for an interrupt immediately before the rename. A later
  SIGINT has no effect. The command completes and the exit is not 130.

## 2. The runner

    RUNNER --root DIR dry-run|build|explain|impact [OPTIONS] [LOC]

- OPTIONS use the langc order: `--force` (dry-run, build, explain),
  `--check-det` (dry-run, build), `--keep-going` and `--events`
  (build). `explain` and `impact` take LOC.
- The runner takes no FILE, no TARGET and no `--db`. The plan is in
  the runner.
- `perform` is not a runner operation. It names an effect, not a plan.
- The runner does not check LOC as an option. Thus `explain --x` gives
  the reply for an unknown location and exit 1.
- A usage error prints this line on stderr and exits 2. The line never
  contains argv[0]:

      usage: runner --root DIR dry-run|build|explain|impact [OPTIONS] [LOC]

- Requirement: on an equal start tree, the reply, stderr, exit status,
  tree and store of `RUNNER --root DIR OP ...` are equal to those of
  `langc --root DIR OP ... FILE TARGET`.
- For a correct command line, one difference is permitted. (After a
  usage error, each program prints its own usage text.) For an unknown
  LOC, langc prints the check reply of FILE with its counts. Those counts are not plan data,
  and one plan must give one byte string. The runner does not contain
  them.
- For an unknown LOC, the runner prints the first line on stdout and
  the second line on stderr. The stderr line is equal to that of langc.
  The exit is 1:

      {"schema":"kiln-native-v1","error":"PLAN_LOC"}
      langc: PLAN_LOC: 0:0: unknown location; give a location of the selected graph

- If the plan table is not valid, the runner prints this line on stdout
  and nothing on stderr. The exit is 1:

      {"schema":"kiln-native-v1","error":"PLAN_TABLE"}

- A static plan starts nothing. A query does not launch a tool and
  does not write.

## 3. First errors

`langc build` makes these checks in this order. The first check that
fails gives the reply. With `--c99`, items 5 and 7 do not apply.

1. The spelling of the command. Usage reply, exit 2.
2. The signal handler. `{"schema":"kiln-host-v1","error":"Io"}`,
   exit 1.
3. FILE. The first diagnostic of the check: one `kiln-check-v1` line
   on stdout and one `langc: CODE: L:C: message; hint` line on stderr,
   exit 1. A file that cannot be read gives the code IO and exit 2.
4. TARGET. Code PLAN_TARGET, "unknown target", exit 1.
5. The search for the compiler. COMPILER_START, exit 1.
6. The work directory and then the source file. OUT_WRITE, exit 1.
7. The start of the compiler, COMPILER_START, and then its end,
   COMPILER_EXIT. Exit 1.
8. The rename to OUT. OUT_WRITE, exit 1.

One limit follows from this order. A compiler file can exist and be
executable but not be able to start. langc finds this only when it
starts the file, after it made the work directory next to OUT. Thus, if
the folder of OUT also does not exist, the reply is OUT_WRITE.

The worker bound (code CAP_EXCEEDED) is part of the check of FILE. Thus
`langc build` makes no runner for a plan with an invalid bound.

The runner makes these checks in this order:

1. Usage, exit 2.
2. The signal handler. `{"schema":"kiln-host-v1","error":"Io"}`,
   exit 1.
3. The plan table. PLAN_TABLE, exit 1.
4. An unknown LOC. PLAN_LOC, exit 1. The tree is not opened.
5. A tree that cannot be opened: `{"schema":"kiln-host-v1","error":"X"}`
   with exit 1. `impact` does not open the tree.
6. After that, the replies of the run guide and the workers guide
   apply without change.

langc and the runner have two more rules for the end of the command:

- If stdout cannot be written, stderr has the line
  `langc: IO: cannot write the result` and the exit is 2. For
  `langc build` this can occur after the rename. OUT is then the new
  file.
- After an interrupt the exit is 130. This has priority over exit 1 and
  over the exit 2 of a stdout fault. There is one exception: when
  `build --session` has its proof file in place, a later interrupt does
  not count. The session guide has the details.

## 4. Emission byte rules

Rules:

- The emitted source is one standalone C99 file. It needs only the C
  library. It does not use SQLite.
- The same checked plan gives the same bytes. The directory of the
  call, the names of FILE, OUT and DB, and the form of the program
  (file, imported or stored) do not change the bytes when the plan
  agrees.
- The file contains no host path, no address, no time, no temporary
  name and no name of OUT, FILE or DB.
- The file does not use `__DATE__`, `__TIME__` or `__FILE__`.
- The text of a plan is data. It is not written as C string literals.
  Each byte is an unsigned decimal value and each text has an explicit
  length. The signedness of plain char and trigraphs then cannot
  change a value.
- Integers have a fixed width and a fixed byte order. Fields have one
  fixed order.
- Each line ends with LF. Generated lines have no CR and no trailing
  space.
- The runner keeps location, owner, rank, alias, key, settings, the
  worker bound k and the effect semantics of the plan.

Layout, in this order:

1. The comment line `/* Kiln native runner. Generated C99. */`.
2. `#define KILN_NATIVE 1`.
3. The feature macros (section 5).
4. The core text (section 5).
5. The plan table.
6. A short `main` that calls `native_main` in src/runcli.c.

The plan table and `main` have this form. N is the number of bytes. A
line has 12 values, and the last line can have fewer:

    static const unsigned char kiln_plan[N] = {
    75,73,76,78,80,76,65,78,1,0,0,0,
    ...
    };
    int main(int argc, char **argv)
    {
        return native_main(argc, argv, kiln_plan, sizeof(kiln_plan));
    }

Plan table, version 1. An integer has 32 bits, least significant byte
first. A text is its length as an integer and then its bytes, without
NUL. The order is:

1. The 8 bytes `KILNPLAN`.
2. The version, 1.
3. The target, a text.
4. The integers count, capacity, workers and worker_cap.
5. The slots, from 0 to count - 1.

Each slot has these fields in this order:

| Field | Form |
|---|---|
| name | text, as in the source |
| tool path, tool digest | text, text |
| deterministic | integer, 0 or 1 |
| cwd | text path, integer source |
| seconds, stdout_cap, stderr_cap | three integers |
| environment | integer count, then for each entry: text name, text value |
| arguments | integer count, then for each argument: integer kind, text path, integer source |
| outputs | integer count, then for each output: text path, integer source |

- The value of source is 0 or 1. A literal argument has its text in the
  path field and the source 0.
- The table does not contain `keys`, `key`, `needs`, `rank` or the plan
  steps. The runner derives the first four with `build_graph`, the
  function that langc uses. The runner does not read the steps. Thus
  the table cannot hold a wrong derived value.
- The runner refuses a table with a wrong magic, version or length. It
  refuses a count or a text over its limit, a NUL in a text and a byte
  after the last field. It also refuses a flag over 1, an unknown
  argument kind and a graph that `build_graph` refuses. The reply is
  PLAN_TABLE.
- The runner does not test for the exact length of a digest text.

Native binary: the compiler can put the name of the source file or of
the output file into the binary. Thus the source name is fixed and the
compiler writes a file with the base name of OUT. This guide does not
claim that two linked runners have equal bytes.

## 5. Core text

The runner code is the real source of nine units, in this order:
sha3.c, graph.c, fs.c, proc.c, stage.c, keys.c, cache.c, runner.c,
runcli.c. There is no second copy of the logic.

Method:

- A generator, test/s10/textgen.c, reads the real files and writes
  src/native_text.h. langc includes that header and copies its bytes
  into each emitted file.
- The generator copies each unit byte for byte. One rule applies to a
  line that starts with `#include "`. At the first include of a
  project header, the text of that header replaces the line, and the
  same rule applies in the header. At each later include of that
  header, the line is dropped.
- This is the order that the preprocessor gives. src/confine.h is
  included by src/proc.c after the system headers of that unit, and
  its text must stay there.
- The generator does not read `#if`. A project include in a conditional
  block is not permitted in the nine units and their headers.
- `make native-test` makes the header again and compares it with
  src/native_text.h byte for byte. A difference stops the test.
- The header holds the text as arrays of unsigned decimal byte values
  with explicit lengths. No array is larger than 65535 bytes.

Feature macros. These units define macros before their first include:

| Unit | Macros, in file order |
|---|---|
| fs.c, stage.c, cache.c, runner.c | `_XOPEN_SOURCE 700`, `_DARWIN_C_SOURCE` |
| proc.c | `_GNU_SOURCE`, `_DARWIN_C_SOURCE`, `_POSIX_C_SOURCE 200809L` |
| runcli.c | `_POSIX_C_SOURCE 200809L` |
| sha3.c, graph.c, keys.c | none |

In one translation unit, only the macros before the first system
header have an effect. The emitted file defines the union first, in
this order and with these exact replacement lists:

    #define _GNU_SOURCE
    #define _DARWIN_C_SOURCE
    #define _POSIX_C_SOURCE 200809L
    #define _XOPEN_SOURCE 700

The later definitions in the units are then identical, and C99 permits
an identical definition. Consequence: in a runner each unit sees a
larger set of library names than in langc. This union compiles with
TinyCC on macOS arm64. It is not compiled on Linux.

Names in one translation unit:

- The nine units compile as one translation unit with TinyCC on macOS
  arm64, with `-std=c99 -Wall -Werror`.
- A static name at file scope must not occur in two of the nine units.
- `BIT(i)` is defined in graph.c, stage.c, keys.c, cache.c, runner.c
  and runcli.c with one identical replacement list. C99 permits this.

src/runcli.c has three entry functions:

- `plan_command` takes the plan and the invocation. langc and the
  runner use this one function for the operations.
- `file_command` takes the File type of the checker. It is under
  `#ifndef KILN_NATIVE`, so the runner does not contain it.
- `native_main` reads the plan table and calls `plan_command`. Only the
  runner contains it.

## 6. Limits

- Keep logical source lines and string literals within 4095 characters
  each. Keep each generated data array within 65535 bytes.
- The runner needs larger objects for its [worker state](WORKERS.md#storage-calculation).
  One ProcResult holds two streams of up to 65535 bytes each, their
  counts and the process status. Each LiveRun retains a result per
  step. Each Worker has room for both attempts. Check these sizes on
  the target host with `make memory-test TCC=tcc`.
- The plan limits are those of src/build.h and src/runtime.h. The
  emitter raises none.
- langc reserves 65536 bytes and the length of the target name for the
  plan table. The plan limits keep each checked plan below this size. A
  larger table gives OUT_WRITE.
- A source package has at most 64 members (PACK_FILES in
  src/runtime.h). See section 7.
- Memory at each event boundary must agree with langc. This is not
  measured.
- New runner code passes a struct by pointer and has no designated
  initializer. These rules avoid two TinyCC faults on macOS arm64. The
  first fault is a call with a struct value and then 4096 bytes or more
  of struct values. The second fault is a plain value after a chained
  designator.
- langc handles SIGINT only. If a different signal ends langc, the work
  directory can stay next to OUT.
- If langc cannot remove the work directory, it gives no fault.
- langc syncs the source file to disk before the next step. It does not
  sync the runner that the compiler makes or the directory of OUT.

## 7. Package accounting

The self-build packs 47 units, 16 headers and host.inputs. That is 64
members, and 64 is the limit. test/self.c requires 47 units and 16
headers. A new file needs a free place first.

- src/native_text.h is one of the 16 headers. It is a generated file
  that is kept with the source.
- The package text is in src/stage.c, its only user. It has no header.
- The emitter is in src/main.c, which is not core text. It has no unit
  of its own.
- No limit is raised, no member is skipped and no compile is hidden.
- The generator and the tests are under test/s10. Tests are not
  package members.

src/confine.h also has one includer (src/proc.c), and no test includes
it. It stays a header. Most of its text is the Linux file policy. A
macOS host does not compile that text, so a move cannot be checked
there.

## 8. Tests

The tests are C programs. Those of S10 are in test/s10.
`make native-test` does these checks:

- It compares src/native_text.h with a new output of the generator.
- test/s10/runner.c tests the plan table and the runner entry.
- test/s10/emit.c tests the command `langc build FILE TARGET -o OUT`.

Five more targets have their own programs:

- `encode-test` runs test/s10/encode.c. It compares the plan table of the
  emitter with the bytes of a separate encoder.
- `pair-test` runs test/s10/pair.c. It does the same steps in langc and in
  a runner, and compares the trees and the stores.
- `native-runners` runs test/s10/graphs90.c. It makes one compiled runner
  for each accepted graph with at most three rules and k = 1, 2, 3: 90
  runners. For each runner, a cold run, a second run and a run in a new
  tree must give the reply and the output files of the model.
- `cli-native` and `worker-native` run test/cli.c and test/workercli.c with
  S10_NATIVE, so that their commands start a runner where one can do the
  same work.

Expected bytes come from a hand calculation or from a separate small
program, never from the emitter under test. Each test must fail before
the code exists, and each expected failure is recorded.

Two tests also have weaker comparisons. pair.c compares the store of
langc with the store of the runner, and has no expected bytes for a
store: two equal wrong stores can pass. Some rows of emit.c take the
expected reply from `langc plan` of the same binary.

The make target `s10-check` runs the S9 gate, then `native-test`,
`encode-test`, `pair-test`, `cli-native` and `worker-native`. Its marker
is `s10 gate: ok`. `make check` runs it as a part of `s11-check`.

The make target `s10-sweep` runs `native-runners`, then the full sweep of
the native plan table (test/graphs.c with S10_NATIVE). The first part
takes 3 to 4 minutes and the second about 40 minutes, so `s10-check`
does not run them.

Both targets have had a full run on macOS arm64 with TinyCC.

test/s10/emit.c also tests a FILE with imports. Each of the four import
forms, and a caller in a different folder, gives the C99 bytes of the
direct file. Qualified names change only the names in the plan table.
After an update, the file import and the live module import give the new
C99 bytes, and the pinned imports give the old bytes.

Some tests have controls that must fail: `plan` and `field` for
native-runners, and S10_FAULT for encode.c. No make target runs these
controls.

At k = 2, native-runners requires a largest peak of 2. At k = 3 it
requires 2 or more, so no test requires three actions at one time. The
peak comes from the reply of the runner. There is no independent witness.

These points have no test yet:

- These cases of the comparison of a runner with langc: three workers, an
  alias, a comment edit that gives an equal object, a new runner after a
  new tool, discovery, packages, and a damaged journal.
- SIGINT to a runner.
- SIGINT to `langc build` during the check of FILE.
- A fault of the signal handler.
- The name rule after `export` (docs/STORE.md) with a FILE for a runner.

## 9. Platforms and open Linux evidence

- macOS arm64 with TinyCC is the only native platform with a test run.
  There is no cross build.
- On macOS the assumption A1 has no kernel enforcement. A runner does
  not change that.
- Linux x86_64 and Linux aarch64: no evidence. No runner was built or
  run on Linux, natively, in a container, in a VM or by emulation.
- A Linux VM on a Mac is a VM, and x86_64 on an arm64 Mac is emulation.
  Neither closes a native Linux gate.

Missing evidence:

1. The full gate through S10 on a native Linux host with TinyCC.
2. A compile of the Linux text of src/confine.h in the one translation
   unit of a runner.
3. The feature macro union with glibc and with musl.
4. The Linux file policy (Landlock or namespaces) with a runner. S9
   did not test it with langc.
5. Power loss.
6. Byte equality of the emitted source on macOS and on Linux for an
   equal plan.
