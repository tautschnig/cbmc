int nondet_int(void);

int main()
{
  int n = nondet_int();
  __CPROVER_assume(n > 0 && n < 3);
  int i = 0;
  if(nondet_int())
    goto inside;
  // a jump into the loop's body: no natural loop, which DFCC does not take
  // for a loop (it gets no contract, and is unwound)
  while(i < n)
  {
  inside:
    i++;
  }
  __CPROVER_assert(i >= 1, "i >= 1");
  return 0;
}
