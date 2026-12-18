#include <sys/stat.h>

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// A slurp helper: reads a stream into a buffer that it grows.
static char *slurp(FILE *f, size_t *length)
{
  size_t size = 0, capacity = 4096;
  char *buffer = malloc(capacity);
  size_t n;
  while((n = fread(buffer + size, 1, capacity - size, f)) > 0)
  {
    size += n;
    if(size == capacity)
    {
      capacity *= 2;
      buffer = realloc(buffer, capacity);
    }
  }
  *length = size;
  return buffer;
}

// The whole file, then its lines in one pass.
static unsigned long count_words(const char *name)
{
  FILE *f = fopen(name, "r");
  size_t length;
  char *text = slurp(f, &length);
  unsigned long words = 0;
  for(char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n"))
  {
    if(line[0] == '#')
      continue;
    words += strlen(line);
  }
  free(text);
  fclose(f);
  return words;
}

// The file's size from fstat, read at once, scanned forward.
static unsigned long count_lines(const char *name)
{
  int fd = open(name, O_RDONLY);
  struct stat st;
  fstat(fd, &st);
  char *b = malloc(st.st_size);
  read(fd, b, st.st_size);
  unsigned long lines = 0;
  for(char *p = b; p < b + st.st_size; ++p)
  {
    if(*p == '\n')
      lines++;
  }
  free(b);
  close(fd);
  return lines;
}

// Standard input read byte by byte into a growing buffer, then one pass
// with memchr.
static unsigned long count_records(void)
{
  size_t size = 0, capacity = 64;
  char *data = malloc(capacity);
  int c;
  while((c = getc(stdin)) != EOF)
  {
    if(size == capacity)
      data = realloc(data, capacity *= 2);
    data[size++] = (char)c;
  }
  unsigned long records = 0;
  const char *end = data + size;
  for(const char *p = data; p < end;)
  {
    const char *q = memchr(p, '\n', end - p);
    if(q == NULL)
      break;
    records++;
    p = q + 1;
  }
  free(data);
  return records;
}

int main(int argc, char **argv)
{
  if(argc < 3)
    return 1;
  unsigned long words = count_words(argv[1]);
  unsigned long lines = count_lines(argv[2]);
  printf("%lu %lu %lu\n", words, lines, count_records());
  return 0;
}
