// A loop whose bound is not expressible over the function's inputs, as its
// counter starts from a value read through a pointer at a variable offset,
// but per entry of the loop.
void f(int *p, int k)
{
  int n = p[k];
  for(int i = 0; i < n; i++)
    ;
}

int main()
{
  return 0;
}
