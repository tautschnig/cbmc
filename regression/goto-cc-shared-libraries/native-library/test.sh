set -e
rm -rf work
mkdir work
cd work

"$GOTO_GCC" -fPIC -shared -o liblib.so ../lib.c
"$GOTO_GCC" -o main ../main.c -L. -llib
# replace the library by a native one, without a goto program
gcc -fPIC -shared -o liblib.so ../lib.c
"$CBMC" main
