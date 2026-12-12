struct table
{
  unsigned long size;
};

// Two definitions of x, each a copy of y
#define COPY2(x, y)                                                            \
  if(v[i] == 1)                                                                \
    x = y;                                                                     \
  if(v[i] == 2)                                                                \
    x = y;

// Ten definitions of x, each a copy of y
#define COPY10(x, y) COPY2(x, y) COPY2(x, y) COPY2(x, y) COPY2(x, y) COPY2(x, y)

// a, b and c are copied into each other in many places, as the scores of a
// dynamic programming loop are: each has 20 definitions that copy one of the
// other two.
void align(struct table *t, const int *v, int n)
{
  unsigned long a = 0;
  unsigned long b = 0;
  unsigned long c = 0;
  for(int i = 0; i < n; ++i)
  {
    COPY10(a, b)
    COPY10(a, c)
    COPY10(b, a)
    COPY10(b, c)
    COPY10(c, a)
    COPY10(c, b)
  }
  t->size = a;
}
