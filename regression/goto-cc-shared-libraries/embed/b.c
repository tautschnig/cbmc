int a_get(int x);

int b_get(int x)
{
  return a_get(x) * 2;
}
