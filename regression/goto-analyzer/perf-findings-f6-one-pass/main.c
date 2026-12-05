// F6 reports an inner loop as a search only if it starts from the
// collection in every iteration of the outer loop; an inner loop that
// shares the outer loop's cursor makes one pass with it (breadth triage B,
// "shared-cursor").

// Negative: the inner loop advances the outer loop's own counter and is
// never restarted (one pass, as spandsp's v42bis_compress).
int runs(const int *a, int n, const int *keys)
{
  int count = 0;
  int k = 0;
  int i = 0;
  while(i < n)
  {
    int key = keys[k++];
    for(; i < n; i++)
      if(a[i] == key)
        break;
    count++;
    i++;
  }
  return count;
}

// Negative: the inner loop starts at the outer index, and the outer loop
// continues where the inner loop stopped (cvs' discard_confusing_lines).
int segments(const int *a, int n, const int *keys)
{
  int c = 0;
  for(int i = 0; i < n; i++)
  {
    int j;
    for(j = i; j < n; j++)
      if(a[j] == keys[i])
        break;
    unsigned length = j - i;
    c++;
    i += length;
  }
  return c;
}

void handle(const char *line, long length);

// Negative: the inner loop starts at the outer cursor, which then moves past
// the inner loop's end (cmark's S_parser_feed).
void lines(const char *buffer, const char *end, const char *seps, int nsep)
{
  int k = 0;
  while(buffer < end)
  {
    const char *eol;
    char sep = seps[k++ % nsep];
    for(eol = buffer; eol < end; ++eol)
      if(*eol == sep)
        break;
    handle(buffer, eol - buffer);
    buffer = eol + 1;
  }
}

// Positive: the inner loop restarts from the first item.
int count_known(const int *a, int n, const int *keys, int m)
{
  int c = 0;
  for(int i = 0; i < m; i++)
    for(int j = 0; j < n; j++)
      if(a[j] == keys[i])
      {
        c++;
        break;
      }
  return c;
}

// Positive: the inner loop starts after the outer index, which the outer
// loop only increments (a duplicate check of the later items).
int later_duplicate(const int *a, int n)
{
  for(int i = 0; i < n; i++)
    for(int j = i + 1; j < n; j++)
      if(a[j] == a[i])
        return i;
  return -1;
}

int main(void)
{
  return 0;
}
