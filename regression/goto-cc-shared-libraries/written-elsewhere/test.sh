set -e
rm -rf work
mkdir -p work/out
cd work

"$GOTO_GCC" -fPIC -shared -o liblib.so ../lib.c
"$GOTO_GCC" -o main ../main.c -L. -llib
# a different library of the same name next to the output
"$GOTO_GCC" -fPIC -shared -o out/liblib.so ../other.c

"$GOTO_INSTRUMENT" --no-load-shared-libraries main out/main.gb
"$CBMC" out/main.gb
