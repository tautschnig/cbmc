void f(int x)
{
  if(x)
    goto l2;
l1:
  x--;
l2:
  if(x > 0)
    goto l1;
}
