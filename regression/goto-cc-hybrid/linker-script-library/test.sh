# GNU ld reads an input file that is neither an object file nor an archive as
# a linker script, and links the files that its INPUT and GROUP commands name.
# glibc's libc.so and libm.a are such scripts.

goto-gcc -c ../main.c ../util.c ../other.c
mkdir lib
ar rc lib/libutil-impl.a util.o
ar rc libother.a other.o
# A linker script named like an archive. As with ld, libutil-impl.a is found
# in the directory of the script, libother.a in the library search path.
cat > lib/libx.a <<'EOS'
/* GNU ld script */
GROUP ( libutil-impl.a AS_NEEDED ( -lother ) )
EOS
# A linker script named like a shared library, naming another script.
cat > lib/liby.so <<'EOS'
INPUT(-lx)
EOS

echo "== libx.a"
goto-gcc -o main-x main.o -Llib -L. -lx && ./main-x && cbmc main-x
echo "== liby.so"
goto-gcc -o main-y main.o -Llib -L. -ly && ./main-y && cbmc main-y
