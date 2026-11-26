set -e
rm -rf work
mkdir -p work/other
cd work

"$GOTO_GCC" -fPIC -shared -o libcounter.so ../counter.c
"$GOTO_GCC" -o main ../main.c -L. -lcounter
mv libcounter.so other/

echo "== without search path"
"$CBMC" main || true
echo "== with search path"
"$CBMC" --shared-library-path other main
