set -e
rm -rf work
mkdir -p work/build work/BUILDROOT/usr/lib64
cd work
root=$PWD/BUILDROOT

# As libtool relinks a library at "make install": liba.so.1 is installed in
# the install tree first, and libb.so.1 is linked against that copy.
"$GOTO_GCC" -fPIC -shared -Wl,-soname,liba.so.1 \
  -o BUILDROOT/usr/lib64/liba.so.1 ../a.c
ln -s liba.so.1 BUILDROOT/usr/lib64/liba.so
"$GOTO_GCC" -fPIC -shared -Wl,-soname,libb.so.1 -o build/libb.so.1 ../b.c \
  -L"$root"/usr/lib64 -la
cp build/libb.so.1 BUILDROOT/usr/lib64/libb.so.1

# rpm's check-buildroot rejects installed files that contain this path
if grep -rlF "$root" BUILDROOT
then
  echo "install tree path recorded"
fi

echo "== build tree"
"$CBMC" --function b_get build/libb.so.1

# installed elsewhere: libb.so.1 finds liba.so.1 next to it
mv BUILDROOT installed
echo "== installed"
"$CBMC" --function b_get installed/usr/lib64/libb.so.1
