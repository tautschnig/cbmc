set -e
rm -rf work
mkdir work
cd work

"$GOTO_GCC" -c ../main.c ../g.c
gcc main.o g.o -o main

"$CBMC" --function main main
