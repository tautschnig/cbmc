struct S
{
  unsigned i;
  unsigned n;
  short c;
};

void f(struct S *s, struct S *t)
{
  while(s->i < s->n)
  {
    s->i++;
    s->c = 0;
    t->n = 0;
  }
}
