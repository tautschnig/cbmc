set -e
rm -rf work
mkdir work
cd work

"$GOTO_GCC" -fPIC -shared -o liba.so ../a.c
"$GOTO_GCC" -fPIC -shared -o libb.so ../b.c -L. -la
"$GOTO_GCC" -o main ../main.c -L. -lb -la

"$CBMC" --no-load-shared-libraries main
