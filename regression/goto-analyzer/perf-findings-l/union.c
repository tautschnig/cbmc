// The detector-only options with L: a padded record per input line (L-pad),
// a reply written one byte at a time (S1) and a strlen per iteration (F2).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct record
{
  char kind;
  long id;
  char flag;
  long offset;
  char mark;
  long length;
  struct record *next;
};

struct record *records;

void read_records(FILE *f)
{
  char line[256];
  while(fgets(line, sizeof(line), f) != NULL)
  {
    struct record *r = malloc(sizeof(struct record));
    r->kind = line[0];
    r->next = records;
    records = r;
  }
}

// S1: the reply, one byte per system call
void reply(int client, const char *buf, size_t length)
{
  for(size_t i = 0; i < length; ++i)
    write(client, buf + i, 1);
}

// F2: strlen of a string the loop does not modify, per iteration
int count_spaces(const char *s)
{
  int spaces = 0;
  for(size_t i = 0; i < strlen(s); ++i)
    spaces += s[i] == ' ';
  return spaces;
}

int main(int argc, char **argv)
{
  read_records(stdin);
  reply(1, argv[1], strlen(argv[1]));
  return count_spaces(argv[1]);
}
