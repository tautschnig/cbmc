struct counter
{
  unsigned n;
};

// `a` and `b` each have a single definition, and each is a copy of the
// other: looking through the copies for the value of `c->n` must stop.
void update(struct counter *c, int k)
{
  unsigned a;
  unsigned b;
  if(k)
    a = b;
  else
    b = a;
  c->n = a + 1;
}

// Growth through a local copy is still recognised.
void add_one(struct counter *c)
{
  unsigned n = c->n;
  c->n = n + 1;
}

void use(struct counter *c, int m)
{
  for(int i = 0; i < m; ++i)
  {
    update(c, i);
    add_one(c);
  }
}
