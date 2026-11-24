# With -fcommon, tentative definitions are common symbols, which ld merges into
# one object of the largest size, whatever the order of the object files (as in
# the binutils ld test pr34570).

symbol_size()
{
  readelf -s --wide "$2" | awk -v name="$1" '$8 == name { print $3; exit }'
}

goto-gcc -fcommon -c ../large.c ../small.c
for order in "large.o small.o" "small.o large.o"; do
  # shellcheck disable=SC2086
  goto-gcc -o main $order
  echo "$order: goto-gcc exit code $?"
  echo "$order: native size of foo $(symbol_size foo main)"
  cbmc main --bounds-check | grep -E '^(\[main|VERIFICATION)' | \
    sed "s/^/$order: /"
done
