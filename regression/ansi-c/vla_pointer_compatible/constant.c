int main(void)
{
  int x[3][4];
  // incompatible: the sizes of the element types are both constant and differ
  int(*p)[3][5] = &x;
  return p == 0;
}
