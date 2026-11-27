struct S
{
  unsigned i;
  unsigned n;
};

void f(struct S *s)
{
  while(s->i < s->n)
    s->i++;
}
