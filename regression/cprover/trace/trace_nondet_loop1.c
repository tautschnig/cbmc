int nondet_int();

int main()
{
  int a[2];

  for(int i = 0; i < 2; i++)
    a[i] = nondet_int();

  __CPROVER_assert(!(a[0] == 1 && a[1] == 2), "property 1"); // fails

  return 0;
}
