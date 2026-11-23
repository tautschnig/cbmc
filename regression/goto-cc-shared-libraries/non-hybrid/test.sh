set -e
rm -rf work
mkdir work
cd work

# plain goto binaries, named like shared libraries
"$GOTO_CC" -shared -o liba.so ../a.c
"$GOTO_CC" -shared -o libb.so ../b.c -L. -la
"$GOTO_CC" -o main ../main.c -L. -lb -la

"$GOTO_INSTRUMENT" --no-load-shared-libraries --list-goto-functions main | \
  sed -n "s|^\([a-z_]* /\*.*\)$|main: \1|p"
"$CBMC" main
