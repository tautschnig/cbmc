set -e
rm -rf work
mkdir work
cd work

"$GOTO_GCC" -fPIC -shared -o liba.so ../a.c
"$GOTO_GCC" -fPIC -shared -o libb.so ../b.c -L. -la
# liba.so is copied as well, as libb.so records it
"$GOTO_GCC" --embed-shared-libraries -o main ../main.c -L. -lb \
  -Wl,-rpath-link,.

"$GOTO_INSTRUMENT" --no-load-shared-libraries --list-goto-functions main | \
  sed -n "s|^\([a-z_]* /\*.*\)$|main: \1|p"
"$GOTO_INSTRUMENT" --no-load-shared-libraries --list-symbols main | \
  sed -n "s|^\(__CPROVER_shared_libraries .*\)$|main: \1|p"
rm liba.so libb.so
"$CBMC" main
