set -e
rm -rf work
mkdir work
cd work

"$GOTO_GCC" -fPIC -shared -o libcounter.so ../counter.c
"$GOTO_GCC" -o main ../main.c -L. -lcounter
# the library changes after main was linked
"$GOTO_GCC" -fPIC -shared -o libcounter.so ../counter2.c
"$CBMC" main
