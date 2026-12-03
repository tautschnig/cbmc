# Two goto-cc processes that produce the same output file at the same time,
# as in a parallel make that builds an object file twice, must not use the
# same temporary file. Simulate the other process by files of the names that
# a fixed suffix would give.

mkdir f.o.goto-cc-saved
goto-gcc -c ../f.c -o f.o
echo "goto-gcc exit status $?"
readelf -S f.o | grep -q 'goto-cc' && echo "f.o has a goto-cc section"

mkdir g.o.goto-cc-saved
goto-ld -r -o g.o f.o
echo "goto-ld exit status $?"
readelf -S g.o | grep -q 'goto-cc' && echo "g.o has a goto-cc section"

goto-gcc -S -o f.s ../f.c
mkdir h.o.goto-cc-saved
goto-as -o h.o f.s
echo "goto-as exit status $?"
readelf -S h.o | grep -q 'goto-cc' && echo "h.o has a goto-cc section"

rmdir f.o.goto-cc-saved g.o.goto-cc-saved h.o.goto-cc-saved
for f in *
do
  case "$f" in
    *goto-cc*) echo "unexpected: $f remains" ;;
  esac
done
