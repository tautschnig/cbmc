# The output of a link may be a raw binary, S-record or Intel HEX file (ld
# --oformat, OUTPUT_FORMAT in a linker script). Such files have no sections
# that a loader ignores. objcopy fails on raw binaries and, on S-record files,
# drops the new section and rewrites the header record. goto-gcc and goto-ld
# leave the native output as it is and succeed.

# Runs gcc or ld, as given by the start of the script's name, and converts the
# output to the format given by the rest of the name (ld refuses --oformat with
# AArch64 input files).
cat > gcc-srec <<'SCRIPT'
#!/bin/sh
tool=${0##*/}
format=${tool#*-}
tool=${tool%%-*}
out=a.out
prev=
for arg in "$@"; do
  [ "$prev" = -o ] && out=$arg
  prev=$arg
done
"$tool" "$@" && objcopy -O "$format" "$out" "$out.tmp" && mv "$out.tmp" "$out"
SCRIPT
chmod +x gcc-srec
cp gcc-srec ld-binary

goto-gcc -c ../main.c -o main.o
# native outputs, with the same file names (an S0 record holds the name)
mkdir native

(cd native && ../gcc-srec -o main.srec ../main.o)
goto-gcc --native-compiler ./gcc-srec -Wall -o main.srec main.o
echo "goto-gcc: exit code $?"
cmp -s native/main.srec main.srec && echo "main.srec: same as native"
[ -e main.srec.goto-cc-saved ] || echo "main.srec: no leftovers"

(cd native && ../ld-binary -o main.bin ../main.o -e main)
goto-ld --native-linker ./ld-binary --verbosity 2 -o main.bin main.o -e main
echo "goto-ld: exit code $?"
cmp -s native/main.bin main.bin && echo "main.bin: same as native"
