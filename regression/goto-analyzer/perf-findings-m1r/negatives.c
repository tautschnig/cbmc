#include <sys/mman.h>
#include <sys/stat.h>

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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

// A constant configuration path: a small input.
static int read_settings(void)
{
  FILE *f = fopen("/etc/example/settings", "r");
  size_t length;
  char *text = slurp(f, &length);
  int keys = 0;
  for(char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n"))
    keys += strchr(line, '=') != NULL;
  free(text);
  fclose(f);
  return keys;
}

// Two passes: count the lines, then sum their lengths.
static unsigned long twice(const char *name)
{
  FILE *f = fopen(name, "r");
  size_t length;
  char *text = slurp(f, &length);
  unsigned long lines = 0, total = 0;
  for(size_t i = 0; i < length; ++i)
  {
    if(text[i] == '\n')
      lines++;
  }
  for(size_t i = 0; i < length; ++i)
  {
    if(text[i] != '\n')
      total++;
  }
  free(text);
  fclose(f);
  return lines ? total / lines : 0;
}

// Random access after the read: the file's header holds offsets into it.
static unsigned long random_access(const char *name)
{
  int fd = open(name, O_RDONLY);
  struct stat st;
  fstat(fd, &st);
  unsigned char *b = malloc(st.st_size);
  read(fd, b, st.st_size);
  uint32_t entries = *(uint32_t *)b;
  unsigned long total = 0;
  for(uint32_t i = 0; i < entries; ++i)
  {
    uint32_t offset = ((uint32_t *)b)[i + 1];
    total += b[offset];
  }
  free(b);
  close(fd);
  return total;
}

static int compare(const void *a, const void *b)
{
  return strcmp(*(char *const *)a, *(char *const *)b);
}

// The lines are kept and sorted, as sort and tac do.
static void sort_lines(const char *name)
{
  FILE *f = fopen(name, "r");
  size_t length;
  char *text = slurp(f, &length);
  char **lines = NULL;
  size_t n = 0;
  for(char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n"))
  {
    lines = realloc(lines, (n + 1) * sizeof(char *));
    lines[n++] = line;
  }
  qsort(lines, n, sizeof(char *), compare);
  for(size_t i = 0; i < n; ++i)
    puts(lines[i]);
  free(lines);
  free(text);
  fclose(f);
}

// A mapping used for random access.
static int mapped(const char *name)
{
  int fd = open(name, O_RDONLY);
  struct stat st;
  fstat(fd, &st);
  const unsigned char *m =
    mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
  uint32_t offset = *(const uint32_t *)(m + 8);
  int result = m[offset];
  munmap((void *)m, st.st_size);
  close(fd);
  return result;
}

// A mapping read forward: page cache, not anonymous memory (small).
static unsigned long mapped_lines(const char *name)
{
  int fd = open(name, O_RDONLY);
  struct stat st;
  fstat(fd, &st);
  const char *m = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
  unsigned long lines = 0;
  for(const char *p = m; p < m + st.st_size; ++p)
    lines += *p == '\n';
  munmap((void *)m, st.st_size);
  close(fd);
  return lines;
}

// The size is capped before the read (small).
static unsigned long capped(const char *name)
{
  int fd = open(name, O_RDONLY);
  struct stat st;
  fstat(fd, &st);
  if(st.st_size > 65536)
    return 0;
  char *b = malloc(st.st_size);
  read(fd, b, st.st_size);
  unsigned long lines = 0;
  for(char *p = b; p < b + st.st_size; ++p)
    lines += *p == '\n';
  free(b);
  close(fd);
  return lines;
}

// Each pattern is searched in the whole text: a pass per pattern.
static unsigned long patterns(const char *name, char **words, int count)
{
  FILE *f = fopen(name, "r");
  size_t length;
  char *text = slurp(f, &length);
  unsigned long found = 0;
  for(int i = 0; i < count; ++i)
  {
    for(char *p = text; (p = strstr(p, words[i])) != NULL; ++p)
      found++;
  }
  free(text);
  fclose(f);
  return found;
}

int main(int argc, char **argv)
{
  if(argc < 3)
    return 1;
  sort_lines(argv[1]);
  printf(
    "%d %lu %lu %d %lu %lu %lu\n",
    read_settings(),
    twice(argv[1]),
    random_access(argv[1]),
    mapped(argv[1]),
    mapped_lines(argv[1]),
    capped(argv[1]),
    patterns(argv[1], argv + 2, argc - 2));
  return 0;
}
