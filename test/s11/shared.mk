# kiln-export-v1 make
# lost: refusal of undeclared writes
# lost: content keys
# lost: new run after a changed command
# lost: early cutoff by content
# lost: at most k actions
# lost: program name in argv[0]
# lost: digest check of the tool
# lost: time limit
# lost: limits of the two streams
# lost: recovery from the journal
.POSIX:
.SUFFIXES:
.PHONY: all
all: output/gen/common.c output/obj/slow.o output/obj/fast.o output/out/bin/app
output/gen/common.c: source/src/spec.txt bin/tools/gen
	/bin/rm -rf .kiln-export/a0 && (umask 077 && /bin/mkdir -p .kiln-export/a0/in .kiln-export/a0/out .kiln-export/a0/wd/output/gen/work .kiln-export/a0/in/source/src .kiln-export/a0/out/output/gen) && /bin/cp source/src/spec.txt .kiln-export/a0/in/source/src/spec.txt && /bin/chmod 0400 .kiln-export/a0/in/source/src/spec.txt && (cd ./.kiln-export/a0/wd/output/gen/work && exec /usr/bin/env -i ../../../../../../bin/tools/gen ../../../../in/source/src/spec.txt ../../../../out/output/gen/common.c </dev/null) && test -f .kiln-export/a0/out/output/gen/common.c && test ! -d output/gen/common.c && /bin/mkdir -p output/gen && if ! /usr/bin/cmp -s .kiln-export/a0/out/output/gen/common.c output/gen/common.c; then /usr/bin/touch -r .kiln-export/a0/in .kiln-export/a0/out/output/gen/common.c && /bin/mv -f .kiln-export/a0/out/output/gen/common.c output/gen/common.c; else /usr/bin/touch -r .kiln-export/a0/in output/gen/common.c; fi
output/obj/slow.o: output/gen/common.c bin/usr/bin/cc
	/bin/rm -rf .kiln-export/a1 && (umask 077 && /bin/mkdir -p .kiln-export/a1/in .kiln-export/a1/out .kiln-export/a1/wd/output/obj/work .kiln-export/a1/in/output/gen .kiln-export/a1/out/output/obj) && /bin/cp output/gen/common.c .kiln-export/a1/in/output/gen/common.c && /bin/chmod 0400 .kiln-export/a1/in/output/gen/common.c && (cd ./.kiln-export/a1/wd/output/obj/work && exec /usr/bin/env -i LANG=C LC_ALL=C ../../../../../../bin/usr/bin/cc -c ../../../../in/output/gen/common.c -o ../../../../out/output/obj/slow.o </dev/null) && test -f .kiln-export/a1/out/output/obj/slow.o && test ! -d output/obj/slow.o && /bin/mkdir -p output/obj && if ! /usr/bin/cmp -s .kiln-export/a1/out/output/obj/slow.o output/obj/slow.o; then /usr/bin/touch -r .kiln-export/a1/in .kiln-export/a1/out/output/obj/slow.o && /bin/mv -f .kiln-export/a1/out/output/obj/slow.o output/obj/slow.o; else /usr/bin/touch -r .kiln-export/a1/in output/obj/slow.o; fi
output/obj/fast.o: output/gen/common.c bin/usr/bin/cc
	/bin/rm -rf .kiln-export/a2 && (umask 077 && /bin/mkdir -p .kiln-export/a2/in .kiln-export/a2/out .kiln-export/a2/wd/output/obj/work .kiln-export/a2/in/output/gen .kiln-export/a2/out/output/obj) && /bin/cp output/gen/common.c .kiln-export/a2/in/output/gen/common.c && /bin/chmod 0400 .kiln-export/a2/in/output/gen/common.c && (cd ./.kiln-export/a2/wd/output/obj/work && exec /usr/bin/env -i LANG=C LC_ALL=C ../../../../../../bin/usr/bin/cc -c -DFAST ../../../../in/output/gen/common.c -o ../../../../out/output/obj/fast.o </dev/null) && test -f .kiln-export/a2/out/output/obj/fast.o && test ! -d output/obj/fast.o && /bin/mkdir -p output/obj && if ! /usr/bin/cmp -s .kiln-export/a2/out/output/obj/fast.o output/obj/fast.o; then /usr/bin/touch -r .kiln-export/a2/in .kiln-export/a2/out/output/obj/fast.o && /bin/mv -f .kiln-export/a2/out/output/obj/fast.o output/obj/fast.o; else /usr/bin/touch -r .kiln-export/a2/in output/obj/fast.o; fi
output/out/bin/app: output/obj/fast.o output/obj/slow.o bin/usr/bin/cc
	/bin/rm -rf .kiln-export/a3 && (umask 077 && /bin/mkdir -p .kiln-export/a3/in .kiln-export/a3/out .kiln-export/a3/wd/output/obj/work .kiln-export/a3/in/output/obj .kiln-export/a3/out/output/out/bin) && /bin/cp output/obj/fast.o .kiln-export/a3/in/output/obj/fast.o && /bin/chmod 0400 .kiln-export/a3/in/output/obj/fast.o && /bin/cp output/obj/slow.o .kiln-export/a3/in/output/obj/slow.o && /bin/chmod 0400 .kiln-export/a3/in/output/obj/slow.o && (cd ./.kiln-export/a3/wd/output/obj/work && exec /usr/bin/env -i LANG=C LC_ALL=C ../../../../../../bin/usr/bin/cc ../../../../in/output/obj/fast.o ../../../../in/output/obj/slow.o -o ../../../../out/output/out/bin/app </dev/null) && test -f .kiln-export/a3/out/output/out/bin/app && test ! -d output/out/bin/app && /bin/mkdir -p output/out/bin && if ! /usr/bin/cmp -s .kiln-export/a3/out/output/out/bin/app output/out/bin/app; then /usr/bin/touch -r .kiln-export/a3/in .kiln-export/a3/out/output/out/bin/app && /bin/mv -f .kiln-export/a3/out/output/out/bin/app output/out/bin/app; else /usr/bin/touch -r .kiln-export/a3/in output/out/bin/app; fi
