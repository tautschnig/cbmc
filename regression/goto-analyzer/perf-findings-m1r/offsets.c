// A file format with offsets: the header and directory are read through a
// helper at offsets taken from the data (random access), and a helper that
// reads a line from a cursor (a forward pass); a test function ranks low.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static uint32_t get_u32(const unsigned char *b, size_t offset)
{
  return (uint32_t)b[offset] | (uint32_t)b[offset + 1] << 8 |
         (uint32_t)b[offset + 2] << 16 | (uint32_t)b[offset + 3] << 24;
}

static unsigned char *load(const char *name, size_t *size)
{
  FILE *f = fopen(name, "rb");
  fseek(f, 0, SEEK_END);
  *size = (size_t)ftell(f);
  fseek(f, 0, SEEK_SET);
  unsigned char *b = malloc(*size);
  fread(b, 1, *size, f);
  fclose(f);
  return b;
}

// Tags of a directory whose offset is in the header.
static unsigned long tags(const char *name)
{
  size_t size;
  unsigned char *b = load(name, &size);
  uint32_t directory = get_u32(b, 4);
  uint32_t count = get_u32(b, directory);
  unsigned long sum = 0;
  for(uint32_t i = 0; i < count; ++i)
    sum += get_u32(b, directory + 4 + 8 * i);
  free(b);
  return sum;
}

// The length of the line at a cursor.
static size_t line_length(const unsigned char *p, const unsigned char *end)
{
  size_t n = 0;
  while(p + n < end && p[n] != '\n')
    ++n;
  return n;
}

static unsigned long longest(const char *name)
{
  size_t size;
  unsigned char *b = load(name, &size);
  unsigned long max = 0;
  for(const unsigned char *p = b; p < b + size;)
  {
    size_t n = line_length(p, b + size);
    if(n > max)
      max = n;
    p += n + 1;
  }
  free(b);
  return max;
}

// A test of the loader: the lines of the file named on the command line.
static unsigned long test_load(const char *name)
{
  size_t size;
  unsigned char *b = load(name, &size);
  unsigned long lines = 0;
  for(size_t i = 0; i < size; ++i)
    lines += b[i] == '\n';
  free(b);
  return lines;
}

int main(int argc, char **argv)
{
  if(argc < 2)
    return 1;
  printf("%lu %lu %lu\n", tags(argv[1]), longest(argv[1]), test_load(argv[1]));
  return 0;
}
