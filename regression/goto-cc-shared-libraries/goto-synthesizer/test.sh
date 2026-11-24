set -e
rm -rf work
mkdir work
cd work

"$GOTO_GCC" -fPIC -shared -o liblib.so ../lib.c
"$GOTO_GCC" -o main ../main.c -L. -llib

"$GOTO_SYNTHESIZER" main main.gb
rm liblib.so

"$GOTO_INSTRUMENT" --no-load-shared-libraries --list-goto-functions main.gb | \
  sed -n "s|^\([a-z_]* /\*.*\)$|main.gb: \1|p"
"$CBMC" --no-load-shared-libraries main.gb
