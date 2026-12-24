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
    args = [ "-c" "(umask 077 && /bin/mkdir -p .kiln-export/a0/in .kiln-export/a0/out .kiln-export/a0/wd/output/obj/work .kiln-export/a0/in/source/src .kiln-export/a0/out/output/dep .kiln-export/a0/out/output/obj) && /bin/cp \"\$i0\" .kiln-export/a0/in/source/src/a.c && /bin/chmod 0400 .kiln-export/a0/in/source/src/a.c && (cd ./.kiln-export/a0/wd/output/obj/work && exec /usr/bin/env -i \"\$tool\" ../../../../in/source/src/a.c ../../../../out/output/obj/a.o ../../../../out/output/dep/a.d </dev/null) && test -f .kiln-export/a0/out/output/dep/a.d && test -f .kiln-export/a0/out/output/obj/a.o && /bin/cp .kiln-export/a0/out/output/dep/a.d \"\$o0\" && /bin/cp .kiln-export/a0/out/output/obj/a.o \"\$o1\"" ];
    outputs = [ "o0" "o1" ];
    tool = input ./bin/tools/part;
    i0 = input ./source/src/a.c;
  };
in
{ all = [ a0.o0 a0.o1 ]; }
