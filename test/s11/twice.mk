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
all: output/obj/a.o output/out/app
output/obj/a.o: source/src/a.c bin/usr/bin/cc
	/bin/rm -rf .kiln-export/a0 && (umask 077 && /bin/mkdir -p .kiln-export/a0/in .kiln-export/a0/out .kiln-export/a0/wd/output/obj/work .kiln-export/a0/in/source/src .kiln-export/a0/out/output/obj) && /bin/cp source/src/a.c .kiln-export/a0/in/source/src/a.c && /bin/chmod 0400 .kiln-export/a0/in/source/src/a.c && (cd ./.kiln-export/a0/wd/output/obj/work && exec /usr/bin/env -i ../../../../../../bin/usr/bin/cc -c ../../../../in/source/src/a.c -o ../../../../out/output/obj/a.o </dev/null) && test -f .kiln-export/a0/out/output/obj/a.o && test ! -d output/obj/a.o && /bin/mkdir -p output/obj && if ! /usr/bin/cmp -s .kiln-export/a0/out/output/obj/a.o output/obj/a.o; then /usr/bin/touch -r .kiln-export/a0/in .kiln-export/a0/out/output/obj/a.o && /bin/mv -f .kiln-export/a0/out/output/obj/a.o output/obj/a.o; else /usr/bin/touch -r .kiln-export/a0/in output/obj/a.o; fi
output/out/app: output/obj/a.o bin/usr/bin/cc
	/bin/rm -rf .kiln-export/a1 && (umask 077 && /bin/mkdir -p .kiln-export/a1/in .kiln-export/a1/out .kiln-export/a1/wd/output/obj/work .kiln-export/a1/in/output/obj .kiln-export/a1/out/output/out) && /bin/cp output/obj/a.o .kiln-export/a1/in/output/obj/a.o && /bin/chmod 0400 .kiln-export/a1/in/output/obj/a.o && (cd ./.kiln-export/a1/wd/output/obj/work && exec /usr/bin/env -i ../../../../../../bin/usr/bin/cc ../../../../in/output/obj/a.o ../../../../in/output/obj/a.o -o ../../../../out/output/out/app </dev/null) && test -f .kiln-export/a1/out/output/out/app && test ! -d output/out/app && /bin/mkdir -p output/out && if ! /usr/bin/cmp -s .kiln-export/a1/out/output/out/app output/out/app; then /usr/bin/touch -r .kiln-export/a1/in .kiln-export/a1/out/output/out/app && /bin/mv -f .kiln-export/a1/out/output/out/app output/out/app; else /usr/bin/touch -r .kiln-export/a1/in output/out/app; fi
