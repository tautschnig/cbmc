# Without a native link (plain goto-cc), linking only archives links all their
# members, as before goto-cc modelled the selection of archive members: this
# makes a goto binary of a library.

list_functions()
{
  goto-instrument --list-goto-functions "$2" | \
    sed -n "s|^\([a-z0-9_]*\) /\*.*|$1: \1|p"
}

goto-cc -c ../w1.c ../w2.c ../main.c
ar rc libw.a w1.o w2.o

goto-cc -o lib.gb libw.a
list_functions lib lib.gb
cbmc --function w2 lib.gb

# with an object file, only the members that are needed are linked
goto-cc -o main.gb main.o libw.a
list_functions main main.gb
cbmc main.gb
