struct table
{
  unsigned long size;
};

// `t->size` is set to a doubled value of itself through `y` and `x`. The
// first definition of `y` reaches `x` through four more copies, at a depth
// where only copies are followed, so `x = t->size * 2` is not seen there;
// the second reaches `x` directly, where it is.
void grow(struct table *t, int k)
{
  unsigned long x = 16;
  if(k > 0)
    x = t->size * 2;
  unsigned long p4 = x;
  unsigned long p3 = p4;
  unsigned long p2 = p3;
  unsigned long p1 = p2;
  unsigned long y;
  if(k > 1)
    y = p1;
  else
    y = x;
  t->size = y;
}
