struct S
{
  unsigned i;
  unsigned n;
};

void f(struct S *s, struct S *t)
{
  while(s->i < s->n)
  {
    s->i++;
    t->n = 0;
  }
}
