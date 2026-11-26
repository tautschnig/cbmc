set -e
rm -rf work
mkdir work
cd work

"$GOTO_CC" -c ../a.c ../b.c
ar rcs libab.a a.o b.o
"$GOTO_CC" -shared -o libab.so a.o b.o

echo "== dynamic"
"$GOTO_CC" -o main ../main.c -L. -lab
"$GOTO_INSTRUMENT" --no-load-shared-libraries --list-goto-functions main | \
  sed -n "s|^\([a-z_]* /\*.*\)$|dynamic: \1|p"
echo "== static"
"$GOTO_CC" -static -o main ../main.c -L. -lab
"$GOTO_INSTRUMENT" --no-load-shared-libraries --list-goto-functions main | \
  sed -n "s|^\([a-z_]* /\*.*\)$|static: \1|p"
echo "== archive only"
rm libab.so
"$GOTO_CC" -o main ../main.c -L. -lab
"$GOTO_INSTRUMENT" --no-load-shared-libraries --list-goto-functions main | \
  sed -n "s|^\([a-z_]* /\*.*\)$|archive: \1|p"
"$CBMC" main
