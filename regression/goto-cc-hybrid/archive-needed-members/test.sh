# As with ld, an archive member is linked only if it defines a symbol that is
# undefined at that point. An archive is searched repeatedly, so that the order
# of its members does not matter.

list_functions()
{
  goto-instrument --list-goto-functions "$2" | \
    sed -n "s|^\([a-z0-9_]*\) /\*.*|$1: \1|p"
}

goto-gcc -c ../other.c ../util.c ../util2.c ../util3.c ../first.c ../second.c
# members in reverse order of their dependencies
ar rc libx.a other.o util3.o util2.o util.o
ar rc libfirst.a first.o
ar rc libsecond.a second.o

goto-gcc -DCHOICE=1 -o main ../main.c libx.a -L. -lfirst -lsecond
./main
echo "main: native exit code $?"
list_functions main main
cbmc main

# the first library that defines choose() provides it
goto-gcc -DCHOICE=2 -o main2 ../main.c -L. libx.a -lsecond -lfirst
./main2
echo "main2: native exit code $?"
cbmc main2
