# --whole-archive, -u and groups of archives, as with ld

list_functions()
{
  goto-instrument --list-goto-functions "$2" | \
    sed -n "s|^\([a-z0-9_]*\) /\*.*|$1: \1|p"
}

goto-gcc -fPIC -c ../w1.c ../w2.c ../a1.c ../a2.c ../b1.c ../b2.c ../main.c
ar rc libw.a w1.o w2.o
ar rc liba.a a1.o a2.o
ar rc libb.a b1.o b2.o

# as libtool links convenience archives into shared libraries
goto-gcc -shared -o libwhole.so \
  -Wl,--whole-archive libw.a -Wl,--no-whole-archive
list_functions whole libwhole.so
# nothing references the members
goto-gcc -shared -o libnone.so libw.a
list_functions none libnone.so
goto-gcc -shared -o libu.so -u w2 libw.a
list_functions u libu.so
goto-gcc -shared -o libu2.so -Wl,--undefined=w1 libw.a
list_functions u2 libu2.so
goto-ld -r -o whole-ld.o --whole-archive libw.a --no-whole-archive
list_functions whole-ld whole-ld.o
goto-ld -r -o u-ld.o -u w2 libw.a
list_functions u-ld u-ld.o

# a1 (liba.a) calls b1 (libb.a), which calls a2 (liba.a)
goto-gcc -o main main.o -Wl,--start-group liba.a libb.a -Wl,--end-group
./main && echo "group: native code runs"
list_functions group main
goto-ld -r -o group-ld.o main.o -\( liba.a libb.a -\)
list_functions group-ld group-ld.o
