int nondet_int();

int main()
{
  int y = 0, z = 0;
  _Bool started = 0, d = 0;
  for(;;)
  {
    __CPROVER_assert(d || y == z, "property 1"); // fails in the 4th iteration

    if(started)
    {
      y = z;
      d = !d;
      z = nondet_int();
    }
    else
      started = 1;
  }

  return 0;
}
