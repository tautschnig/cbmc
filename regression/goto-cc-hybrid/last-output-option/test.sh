# As with gcc, ld and as, the last of several -o options names the output.

# gcc: link
goto-gcc -o first -o second ../main.c
# gcc: compile only
goto-gcc -c -o first.o -o second.o ../main.c
# gcc: assemble only, the input for goto-as below
goto-gcc -S -o main.s ../main.c
# as
goto-as -o first-as.o -o second-as.o main.s
# ld, including the --output spelling
goto-ld -r -o first-ld.o --output second-ld.o second.o
goto-ld -r --output=first-ld2.o -o second-ld2.o second.o

for f in first first.o first-as.o first-ld.o first-ld2.o
do
  if [ -e "$f" ]; then echo "unexpected: $f"; fi
done

# the outputs are hybrid binaries: native code and a goto program
./second && echo "second: native code runs"
for f in second.o second-as.o second-ld.o second-ld2.o
do
  gcc -o "run-$f" "$f" && "./run-$f" && echo "$f: native code runs"
done
for f in second second.o second-as.o second-ld.o second-ld2.o
do
  goto-instrument --list-goto-functions "$f" | sed -n "s|^main |$f: main |p"
done

cbmc second
