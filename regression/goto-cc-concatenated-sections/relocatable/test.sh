set -e
rm -rf work
mkdir work
cd work

"$GOTO_GCC" -c ../main.c ../g.c ../h.c

# a relocatable link by ld concatenates the goto-cc sections, too
ld -r g.o h.o -o gh.o

"$CBMC" --function main main.o gh.o

# goto-gcc reads and links all the goto programs of gh.o
"$GOTO_GCC" main.o gh.o -o main
"$CBMC" main
