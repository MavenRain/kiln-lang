# kiln-export-v1 nix
# lost: refusal of undeclared writes
# lost: early cutoff by content
# lost: at most k actions
# lost: program name in argv[0]
# lost: digest check of the tool
# lost: time limit
# lost: limits of the two streams
# lost: recovery from the journal
# note: if the Nix sandbox is off, an action can read undeclared files
let
  input = path: builtins.path { inherit path; name = "kiln-input"; };
  a0 = derivation {
    name = "a0";
    system = builtins.currentSystem;
    builder = "/bin/sh";
    args = [ "-c" "(umask 077 && /bin/mkdir -p .kiln-export/a0/in .kiln-export/a0/out .kiln-export/a0/wd/output/gen/work .kiln-export/a0/in/source/src .kiln-export/a0/out/output/gen) && /bin/cp \"\$i0\" .kiln-export/a0/in/source/src/spec.txt && /bin/chmod 0400 .kiln-export/a0/in/source/src/spec.txt && (cd ./.kiln-export/a0/wd/output/gen/work && exec /usr/bin/env -i \"\$tool\" ../../../../in/source/src/spec.txt ../../../../out/output/gen/common.c </dev/null) && test -f .kiln-export/a0/out/output/gen/common.c && /bin/cp .kiln-export/a0/out/output/gen/common.c \"\$o0\"" ];
    outputs = [ "o0" ];
    tool = input ./bin/tools/gen;
    i0 = input ./source/src/spec.txt;
  };
  a1 = derivation {
    name = "a1";
    system = builtins.currentSystem;
    builder = "/bin/sh";
    args = [ "-c" "(umask 077 && /bin/mkdir -p .kiln-export/a1/in .kiln-export/a1/out .kiln-export/a1/wd/output/obj/work .kiln-export/a1/in/output/gen .kiln-export/a1/out/output/obj) && /bin/cp \"\$i0\" .kiln-export/a1/in/output/gen/common.c && /bin/chmod 0400 .kiln-export/a1/in/output/gen/common.c && (cd ./.kiln-export/a1/wd/output/obj/work && exec /usr/bin/env -i LANG=C LC_ALL=C \"\$tool\" -c ../../../../in/output/gen/common.c -o ../../../../out/output/obj/slow.o </dev/null) && test -f .kiln-export/a1/out/output/obj/slow.o && /bin/cp .kiln-export/a1/out/output/obj/slow.o \"\$o0\"" ];
    outputs = [ "o0" ];
    tool = input ./bin/usr/bin/cc;
    i0 = a0.o0;
  };
  a2 = derivation {
    name = "a2";
    system = builtins.currentSystem;
    builder = "/bin/sh";
    args = [ "-c" "(umask 077 && /bin/mkdir -p .kiln-export/a2/in .kiln-export/a2/out .kiln-export/a2/wd/output/obj/work .kiln-export/a2/in/output/gen .kiln-export/a2/out/output/obj) && /bin/cp \"\$i0\" .kiln-export/a2/in/output/gen/common.c && /bin/chmod 0400 .kiln-export/a2/in/output/gen/common.c && (cd ./.kiln-export/a2/wd/output/obj/work && exec /usr/bin/env -i LANG=C LC_ALL=C \"\$tool\" -c -DFAST ../../../../in/output/gen/common.c -o ../../../../out/output/obj/fast.o </dev/null) && test -f .kiln-export/a2/out/output/obj/fast.o && /bin/cp .kiln-export/a2/out/output/obj/fast.o \"\$o0\"" ];
    outputs = [ "o0" ];
    tool = input ./bin/usr/bin/cc;
    i0 = a0.o0;
  };
  a3 = derivation {
    name = "a3";
    system = builtins.currentSystem;
    builder = "/bin/sh";
    args = [ "-c" "(umask 077 && /bin/mkdir -p .kiln-export/a3/in .kiln-export/a3/out .kiln-export/a3/wd/output/obj/work .kiln-export/a3/in/output/obj .kiln-export/a3/out/output/out/bin) && /bin/cp \"\$i0\" .kiln-export/a3/in/output/obj/fast.o && /bin/chmod 0400 .kiln-export/a3/in/output/obj/fast.o && /bin/cp \"\$i1\" .kiln-export/a3/in/output/obj/slow.o && /bin/chmod 0400 .kiln-export/a3/in/output/obj/slow.o && (cd ./.kiln-export/a3/wd/output/obj/work && exec /usr/bin/env -i LANG=C LC_ALL=C \"\$tool\" ../../../../in/output/obj/fast.o ../../../../in/output/obj/slow.o -o ../../../../out/output/out/bin/app </dev/null) && test -f .kiln-export/a3/out/output/out/bin/app && /bin/cp .kiln-export/a3/out/output/out/bin/app \"\$o0\"" ];
    outputs = [ "o0" ];
    tool = input ./bin/usr/bin/cc;
    i0 = a2.o0;
    i1 = a1.o0;
  };
in
{ all = [ a0.o0 a1.o0 a2.o0 a3.o0 ]; }
