set -e
rm -rf work
mkdir work
cd work

# libb.so links against liba.so, main against both
"$GOTO_GCC" -fPIC -shared -o liba.so ../a.c
"$GOTO_GCC" -fPIC -shared -o libb.so ../b.c -L. -la
"$GOTO_GCC" -o main ../main.c -L. -lb -la

# the goto functions and the record of each file, prefixed by the file name
for f in libb.so main
do
  "$GOTO_INSTRUMENT" --no-load-shared-libraries --list-goto-functions "$f" | \
    sed -n "s|^\([a-z_]* /\*.*\)$|$f: \1|p"
  "$GOTO_INSTRUMENT" --no-load-shared-libraries --list-symbols "$f" | \
    sed -n "s|^\(__CPROVER_shared_libraries .*\)$|$f: \1|p"
done

echo "== goto-analyzer"
"$GOTO_ANALYZER" --list-goto-functions main
echo "== cbmc"
"$CBMC" main
