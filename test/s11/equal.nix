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
    args = [ "-c" "(umask 077 && /bin/mkdir -p .kiln-export/a0/in .kiln-export/a0/out .kiln-export/a0/wd/output/obj/work .kiln-export/a0/in/source/src .kiln-export/a0/out/output/obj) && /bin/cp \"\$i0\" .kiln-export/a0/in/source/src/a.c && /bin/chmod 0400 .kiln-export/a0/in/source/src/a.c && (cd ./.kiln-export/a0/wd/output/obj/work && exec /usr/bin/env -i \"\$tool\" ../../../../in/source/src/a.c ../../../../out/output/obj/one.o </dev/null) && test -f .kiln-export/a0/out/output/obj/one.o && /bin/cp .kiln-export/a0/out/output/obj/one.o \"\$o0\"" ];
    outputs = [ "o0" ];
    tool = input ./bin/usr/bin/cc;
    i0 = input ./source/src/a.c;
  };
  a1 = derivation {
    name = "a1";
    system = builtins.currentSystem;
    builder = "/bin/sh";
    args = [ "-c" "(umask 077 && /bin/mkdir -p .kiln-export/a1/in .kiln-export/a1/out .kiln-export/a1/wd/output/obj/work .kiln-export/a1/in/source/src .kiln-export/a1/out/output/obj) && /bin/cp \"\$i0\" .kiln-export/a1/in/source/src/a.c && /bin/chmod 0400 .kiln-export/a1/in/source/src/a.c && (cd ./.kiln-export/a1/wd/output/obj/work && exec /usr/bin/env -i \"\$tool\" ../../../../in/source/src/a.c ../../../../out/output/obj/two.o </dev/null) && test -f .kiln-export/a1/out/output/obj/two.o && /bin/cp .kiln-export/a1/out/output/obj/two.o \"\$o0\"" ];
    outputs = [ "o0" ];
    tool = input ./bin/usr/bin/cc;
    i0 = input ./source/src/a.c;
  };
  a2 = derivation {
    name = "a2";
    system = builtins.currentSystem;
    builder = "/bin/sh";
    args = [ "-c" "(umask 077 && /bin/mkdir -p .kiln-export/a2/in .kiln-export/a2/out .kiln-export/a2/wd/output/obj/work .kiln-export/a2/in/output/obj .kiln-export/a2/out/output/out) && /bin/cp \"\$i0\" .kiln-export/a2/in/output/obj/two.o && /bin/chmod 0400 .kiln-export/a2/in/output/obj/two.o && (cd ./.kiln-export/a2/wd/output/obj/work && exec /usr/bin/env -i \"\$tool\" ../../../../in/output/obj/two.o ../../../../out/output/out/app </dev/null) && test -f .kiln-export/a2/out/output/out/app && /bin/cp .kiln-export/a2/out/output/out/app \"\$o0\"" ];
    outputs = [ "o0" ];
    tool = input ./bin/usr/bin/cc;
    i0 = a1.o0;
  };
in
{ all = [ a0.o0 a1.o0 a2.o0 ]; }
