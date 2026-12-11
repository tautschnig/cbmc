#include <stdio.h>

// a progress dot per 1000 lines: once per 1000 iterations
void read_entries(FILE *in)
{
  char line[256];
  unsigned count = 0;
  while(fgets(line, sizeof line, in) != NULL)
  {
    ++count;
    if(count % 1000 == 0)
    {
      putchar('.');
      fflush(stdout);
    }
  }
}

// a counter reset every 100 records
void save_records(FILE *out, const int *records, size_t n)
{
  int pending = 0;
  for(size_t i = 0; i < n; i++)
  {
    fprintf(out, "%d\n", records[i]);
    if(++pending == 100)
    {
      fflush(out);
      pending = 0;
    }
  }
}

// a counter in the callee, reset every 500 calls
static void maybe_flush(FILE *out)
{
  static int calls;
  if(++calls >= 500)
  {
    fflush(out);
    calls = 0;
  }
}

void save_values(FILE *out, const int *values, size_t n)
{
  for(size_t i = 0; i < n; i++)
  {
    fprintf(out, "%d\n", values[i]);
    maybe_flush(out);
  }
}

// every fourth line: still nearly per line, ranked down by 4
void save_pairs(FILE *out, const int *values, size_t n)
{
  for(size_t i = 0; i < n; i++)
  {
    fprintf(out, "%d\n", values[i]);
    if((i & 3) == 0)
      fflush(out);
  }
}

// a test of a value that the loop does not reset: once per line
void save_marked(FILE *out, const int *values, size_t n)
{
  for(size_t i = 0; i < n; i++)
  {
    fprintf(out, "%d\n", values[i]);
    if(values[i] == 100)
      fflush(out);
  }
}

// all lines but every 1000th: per line
void save_most(FILE *out, const int *values, size_t n)
{
  for(size_t i = 0; i < n; i++)
  {
    fprintf(out, "%d\n", values[i]);
    if(i % 1000 != 0)
      fflush(out);
  }
}

// a progress bar
static void progress_update(double done)
{
  printf("\r%3d%%", (int)(done * 100));
  fflush(stdout);
}

void convert(FILE *in, FILE *out, size_t total)
{
  char line[256];
  size_t done = 0;
  while(fgets(line, sizeof line, in) != NULL)
  {
    fputs(line, out);
    progress_update((double)++done / total);
  }
}

// two counting loops per line, then a flush per line: the exit of the first
// counting loop is not a guard
void histogram_lines(FILE *out, const unsigned char *rows, size_t n, int width)
{
  unsigned hist[256];
  for(size_t j = 0; j < n; j++)
  {
    int i;
    for(i = 0; i < 256; i++)
      hist[i] = 0;
    for(i = 0; i < width; i++)
      hist[rows[j * width + i]]++;
    fprintf(out, "%u\n", hist[0]);
    fflush(out);
  }
}

// a field of each value, and a flag that the loop does not change: not
// counters
void save_versions(FILE *out, const unsigned *versions, size_t n, int flags)
{
  for(size_t i = 0; i < n; i++)
  {
    fprintf(out, "%u\n", versions[i]);
    if(((versions[i] >> 12) & 0x3ff) == 0)
      fflush(out);
    if((flags & 3) == 0)
      fflush(out);
  }
}
