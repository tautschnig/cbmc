# A failure to extract an archive leaves the working directory unchanged, so
# that later relative file names are still found.

goto-cc -c ../main.c -o main.o
# an archive whose only member is truncated
printf '!<arch>\n%-16s%-12s%-6s%-6s%-8s%-10s`\nabc' foo.o/ 0 0 0 644 1000 \
  > libbad.a

goto-cc -o main.gb main.o -L. -lbad
cbmc main.gb
goto-cc -o main2.gb libbad.a main.o
cbmc main2.gb
