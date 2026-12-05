set -e
rm -rf work
mkdir work
cd work

"$GOTO_GCC" -fPIC -shared -Wl,-soname,libtable.so.1 -o libtable.so.1 ../lib.c
"$GOTO_ANALYZER" libtable.so.1 --perf-findings \
  --perf-summaries-meta flavour=canonical \
  --perf-summaries-out full.json --perf-interface-out interface.json
# What each file says it is, the functions it has and the struct types its
# facts are about.
for f in full interface; do
  grep -o '"kind": "\(full\|interface\)"\|"soname": "[^"]*"\|"name": "[A-Za-z_]*"\|"tag-[a-z]*"' \
    $f.json | sort -u | sed "s/^/$f: /"
done
"$GOTO_ANALYZER" ../client.c --perf-findings --perf-summaries interface.json
