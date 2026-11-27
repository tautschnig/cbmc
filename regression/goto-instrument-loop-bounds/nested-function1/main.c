// A GCC nested function that resets a counter of the enclosing function:
// the loop does not terminate for n > 0.
void f(int n)
{
  int i = 0;
  void reset(void)
  {
    // the loop keeps reset from being inlined
    for(int k = 0; k < 2; k++)
      i = 0;
  }
  while(i < n)
  {
    i++;
    reset();
  }
}

int main()
{
  return 0;
}
