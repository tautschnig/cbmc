#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// A command-line tool: it keeps a node per input line until it exits.

struct line
{
  struct line *next;
  char text[80];
};

struct line *lines;

int main(int argc, char **argv)
{
  char buf[80];
  while(fgets(buf, sizeof(buf), stdin) != NULL)
  {
    struct line *l = malloc(sizeof(struct line));
    strcpy(l->text, buf);
    l->next = lines;
    lines = l;
  }
  return 0;
}
