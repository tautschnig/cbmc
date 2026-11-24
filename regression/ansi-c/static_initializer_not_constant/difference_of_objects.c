int x, y;
long d = (char *)&x - (char *)&y;
int main(void)
{
  return d != 0;
}
