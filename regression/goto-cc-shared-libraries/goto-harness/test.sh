set -e
rm -rf work
mkdir work
cd work

"$GOTO_GCC" -fPIC -shared -o liblib.so ../lib.c
"$GOTO_GCC" -o main ../main.c -L. -llib

# main does not declare lib_unused: goto-harness finds it in liblib.so
"$GOTO_HARNESS" --harness-function-name harness --harness-type call-function \
  --function lib_unused main harness.gb
rm liblib.so

"$GOTO_INSTRUMENT" --no-load-shared-libraries --list-goto-functions \
  harness.gb | sed -n "s|^\([a-z_]* /\*.*\)$|harness.gb: \1|p"
"$CBMC" --no-load-shared-libraries --function harness harness.gb
