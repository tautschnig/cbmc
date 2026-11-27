struct S
{
  unsigned i;
  unsigned n;
  short c;
};

void touch(struct S *p)
{
  p->c = 0;
}

void reset(struct S *p)
{
  p->n = 0;
}

void f(struct S *s)
{
  while(s->i < s->n)
  {
    s->i++;
    touch(s);
  }
  while(s->i < s->n)
  {
    s->i++;
    reset(s);
  }
}
