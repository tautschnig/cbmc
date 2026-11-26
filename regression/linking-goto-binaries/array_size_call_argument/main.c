extern char foo[];
char *last(char *p);

int main(void)
{
  // the size of foo is only known once supp.c is linked
  char *p = last(foo);
  *p = 1;
  return 0;
}
