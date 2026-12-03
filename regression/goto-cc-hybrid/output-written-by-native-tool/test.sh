# goto-gcc must not write its goto binary to the output file: a process that
# reads the output while goto-gcc runs (such as the linker of a parallel make
# that builds the same object file) would find a file that is not an object
# file, or none at all. The output file holds what the native compiler wrote,
# and then the hybrid binary.

goto-gcc -c ../f.c -o f.o
cp f.o f.o.before

# a native compiler that checks the output file before compiling, as a
# concurrent reader would see it
cat > native-gcc <<'NATIVE'
#!/bin/sh
if ! cmp -s f.o f.o.before
then
  echo "unexpected: f.o changed before the native compiler ran" >&2
  exit 1
fi
exec gcc "$@"
NATIVE
chmod +x native-gcc

goto-gcc --native-compiler ./native-gcc -c ../f.c -o f.o
echo "goto-gcc exit status $?"

readelf -S f.o | grep -q 'goto-cc' && echo "f.o has a goto-cc section"
for f in *
do
  case "$f" in
    *goto-cc*) echo "unexpected: $f remains" ;;
  esac
done
