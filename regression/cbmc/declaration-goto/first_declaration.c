int n;

int main(void)
{
  {
    // The declaration of x is the first instruction of main. The goto below
    // enters the scope of x, so it hops to this declaration, which must not
    // re-run the initialisation of the flag that the hop depends on.
    int x;
    n += 10;
  L:
    n++;
  }
  if(n < 13)
    goto L;
  __CPROVER_assert(n == 13, "goto L does not execute n += 10");
  return 0;
}
