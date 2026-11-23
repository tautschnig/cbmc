set -e
rm -rf work
mkdir work
cd work

"$GOTO_GCC" -fPIC -shared -Wl,-Bsymbolic -o libl.so ../lib.c
"$GOTO_GCC" -o main ../main.c -L. -ll
"$CBMC" main
