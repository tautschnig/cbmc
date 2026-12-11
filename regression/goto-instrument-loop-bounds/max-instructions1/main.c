// A loop-free callee is inlined before the translation, so the function
// that the loop bound analysis translates is larger than its own body, up
// to the limit of --loop-bounds-max-instructions.
static int step(int x)
{
  int y = x + 1;
  y = y * 3;
  y = y - x;
  y = y ^ 5;
  return y;
}

int count(int n)
{
  int s = 0;
  for(int i = 0; i < n; ++i)
    s = step(s) + step(i);
  return s;
}

int main(void)
{
  return count(10);
}
