set -e
rm -rf work
mkdir work
cd work

"$GOTO_GCC" -fPIC -shared -o libmain.so ../libmain.c
"$GOTO_GCC" -o exe ../exe.c -L. -lmain
"$CBMC" exe
