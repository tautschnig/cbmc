typedef void (*generic_fnt)(void);

static int f(int x)
{
  return x + 1;
}

static int g(int x)
{
  __CPROVER_assert(x != 2, "g is not called with 2");
  return x - 1;
}

struct entryt
{
  int id;
  generic_fnt fn;
};

int nondet_int(void);

int main()
{
  // Converting a pointer to a function to another function pointer type and
  // back yields a pointer equal to the original one (C11 6.3.2.3p8).
  generic_fnt p = (generic_fnt)f;
  int (*fp)(int) = (int (*)(int))p;
  int r = fp(1);
  __CPROVER_assert(r == 2, "f is called");

  // The same for g, which must remain reachable.
  int (*gp)(int) = g;
  generic_fnt q = (generic_fnt)gp;
  ((int (*)(int))q)(r);

  // A struct initialised with a converted pointer.
  struct entryt e = {1, (generic_fnt)f};
  int t = ((int (*)(int))e.fn)(1);
  __CPROVER_assert(t == 2, "f is called through e.fn");

  // Either function, after a merge.
  generic_fnt either;
  if(nondet_int())
    either = (generic_fnt)f;
  else
    either = (generic_fnt)g;
  ((int (*)(int))either)(2);

  return 0;
}
