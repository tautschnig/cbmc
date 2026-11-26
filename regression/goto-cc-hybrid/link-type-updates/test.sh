# The type of foo changes in two steps of linking the object files: from
# char[] (main.o) to char[0] (zero.o) to char[8] (def.o). All functions must
# then use the last type, that of the symbol foo.

goto-cc -c ../main.c ../zero.c ../def.c
goto-cc -o main.gb main.o zero.o def.o
cbmc main.gb --bounds-check --pointer-check
