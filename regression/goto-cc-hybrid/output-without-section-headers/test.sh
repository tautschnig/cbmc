# The output of a link may be an ELF file without section headers (ld -z
# nosectionheader, objcopy --strip-section-headers). objcopy cannot add a
# section to such a file. goto-gcc and goto-ld leave the native output as it is
# and succeed.

# Runs gcc or ld, as given by the start of the script's name, and then removes
# the section header table from the output, as ld -z nosectionheader does (ld
# before 2.41 does not support that option): sets e_shoff, e_shentsize, e_shnum
# and e_shstrndx to zero.
cat > gcc-no-shdr <<'SCRIPT'
#!/bin/sh
tool=${0##*/}
tool=${tool%%-*}
out=a.out
prev=
for arg in "$@"; do
  [ "$prev" = -o ] && out=$arg
  prev=$arg
done
"$tool" "$@" || exit $?
case $(od -An -tu1 -j4 -N1 "$out" | tr -d ' ') in
  1) fields="32:4 46:6" ;;
  2) fields="40:8 58:6" ;;
  *) exit 1 ;;
esac
for field in $fields; do
  dd if=/dev/zero of="$out" bs=1 seek="${field%:*}" count="${field#*:}" \
    conv=notrunc 2>/dev/null
done
SCRIPT
chmod +x gcc-no-shdr
cp gcc-no-shdr ld-no-shdr

no_section_headers()
{
  if LC_ALL=C readelf -S "$1" 2>&1 | grep -q 'There are no sections'; then
    echo "$1: no section headers"
  fi
}

goto-gcc -c ../main.c -o main.o
# native outputs, with the same file names
mkdir native

(cd native && ../gcc-no-shdr -o main ../main.o)
goto-gcc --native-compiler ./gcc-no-shdr -Wall -o main main.o
echo "goto-gcc: exit code $?"
no_section_headers main
cmp -s native/main main && echo "main: same as native"
[ -e main.goto-cc-saved ] || echo "main: no leftovers"
./main
echo "main: native exit code $?"

(cd native && ../ld-no-shdr -o main-ld ../main.o -e main)
goto-ld --native-linker ./ld-no-shdr --verbosity 2 -o main-ld main.o -e main
echo "goto-ld: exit code $?"
no_section_headers main-ld
cmp -s native/main-ld main-ld && echo "main-ld: same as native"
