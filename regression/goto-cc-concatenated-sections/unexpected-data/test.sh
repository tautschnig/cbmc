set -e
rm -rf work
mkdir work
cd work

"$GOTO_GCC" -c ../g.c
objcopy --dump-section goto-cc=goto-cc.section g.o
printf 'not a goto program' >> goto-cc.section
objcopy --update-section goto-cc=goto-cc.section g.o

"$CBMC" --function g g.o
