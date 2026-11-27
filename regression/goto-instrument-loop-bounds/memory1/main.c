// Loops whose control depends on memory: a scan to the terminating zero, a
// counter bounded by a field read through a parameter, and a pointer that
// moves through an array.
struct buffer
{
  int n;
  int *data;
};

unsigned long length(const char *s)
{
  const char *p = s;
  while(*p != 0)
    p++;
  return p - s;
}

int sum(struct buffer *b)
{
  int total = 0;
  for(int i = 0; i < b->n; i++)
    total += b->data[i];
  return total;
}

void clear(int *a, int *end)
{
  for(int *p = a; p < end; p++)
    *p = 0;
}

int main()
{
  return 0;
}
