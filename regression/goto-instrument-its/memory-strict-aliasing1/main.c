struct S
{
  unsigned i;
  unsigned n;
};

void f(struct S *s, short *q, char *c)
{
  while(s->i < s->n)
  {
    s->i++;
    *q = 0;
  }
  while(s->i < s->n)
  {
    s->i++;
    *c = 0;
  }
}
