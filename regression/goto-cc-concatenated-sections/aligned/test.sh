set -e
rm -rf work
mkdir work
cd work

"$GOTO_GCC" -c ../main.c ../g.c ../h.c

# The linker aligns the section of each input, filling the gaps with zero
# bytes.
for o in main.o g.o h.o
do
  objcopy --set-section-alignment goto-cc=64 $o
done
gcc main.o g.o h.o -o main

"$CBMC" --function main main
