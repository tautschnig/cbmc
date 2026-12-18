// Helpers that fill the caller's buffer, descriptors that start as 0, and
// paths in struct members.
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct buffer
{
  char *data;
  size_t length, capacity;
};

// Fills the caller's buffer with the whole input and pads it with zeros.
static int read_stream(struct buffer *b, int fd)
{
  b->length = 0;
  b->capacity = 4096;
  b->data = malloc(b->capacity + 16);
  ssize_t n;
  while((n = read(fd, b->data + b->length, b->capacity - b->length)) > 0)
  {
    b->length += (size_t)n;
    if(b->length == b->capacity)
      b->data = realloc(b->data, (b->capacity *= 2) + 16);
  }
  memset(b->data + b->length, 0, 16);
  return n < 0 ? -1 : 0;
}

struct source
{
  const char *name;
};

// The input named on the command line.
static struct source input;

static char *slurp(FILE *f)
{
  size_t size = 0, capacity = 4096;
  char *text = malloc(capacity + 1);
  size_t n;
  while((n = fread(text + size, 1, capacity - size, f)) > 0)
  {
    size += n;
    if(size == capacity)
      text = realloc(text, (capacity *= 2) + 1);
  }
  text[size] = 0;
  return text;
}

// Defaults from a constant path in a member of a local variable.
static int defaults(void)
{
  struct source d;
  d.name = "/usr/share/example/defaults";
  FILE *f = fopen(d.name, "r");
  char *text = slurp(f);
  int keys = 0;
  for(char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n"))
    keys += strchr(line, '=') != NULL;
  free(text);
  fclose(f);
  return keys;
}

// The file in the global's member, from the command line.
static int records(void)
{
  FILE *f = fopen(input.name, "r");
  char *text = slurp(f);
  int count = 0;
  for(char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n"))
    count++;
  free(text);
  fclose(f);
  return count;
}

int main(int argc, char **argv)
{
  int fd = 0;
  if(argc > 1)
    fd = open(argv[1], O_RDONLY);
  struct buffer in;
  if(read_stream(&in, fd) < 0)
    return 1;
  unsigned long lines = 0;
  for(const char *p = in.data; p < in.data + in.length; ++p)
    lines += *p == '\n';
  free(in.data);
  if(argc > 2)
    input.name = argv[2];
  printf("%lu %d %d\n", lines, defaults(), records());
  return 0;
}
