set -e
rm -rf work
mkdir work
cd work

"$GOTO_GCC" -c ../main.c ../g.c ../h.c

# Link natively, as a build does that invokes the linker directly, or after
# goto-cc failed to link: the goto-cc section of the output holds the goto
# programs of main.o, g.o and h.o, back to back.
gcc main.o g.o h.o -o main

"$GOTO_INSTRUMENT" --list-goto-functions main | \
  sed -n 's|^\([gh] /\*.*\)$|main: \1|p'
"$CBMC" --function main main
