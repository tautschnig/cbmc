int nondet_int();

int main()
{
  int x = 0, y = 0, z = 0, w = 0;

  // the third choice ends up in y, the first in z
  while(x < 3)
  {
    y = nondet_int();
    x++;
    w = z;
    if(x == 1)
      z = y;
  }

  __CPROVER_assert(y == z, "property 1"); // fails

  return 0;
}
