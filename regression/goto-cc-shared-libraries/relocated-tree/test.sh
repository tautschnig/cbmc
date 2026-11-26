set -e
rm -rf work
mkdir -p work/build/lib work/build/bin
cd work

# lib/libcounter.so is a symbolic link to lib/libcounter.so.1.0, as built by
# libtool
"$GOTO_GCC" -fPIC -shared -o build/lib/libcounter.so.1.0 ../src/counter.c
ln -s libcounter.so.1.0 build/lib/libcounter.so
"$GOTO_GCC" -o build/bin/main ../src/main.c -Lbuild/lib -lcounter

# move the tree, and drop the symbolic link (as copying only the regular files
# would)
mv build moved
rm moved/lib/libcounter.so
"$CBMC" moved/bin/main
