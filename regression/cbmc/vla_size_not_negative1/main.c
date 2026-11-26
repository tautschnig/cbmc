int nondet_int(void);
unsigned nondet_unsigned(void);

int main()
{
  int n = nondet_int();
  int a[n];
  int m = nondet_int();
  __CPROVER_assume(m >= 0 && m < 10);
  int b[m];
  int k = nondet_int();
  __CPROVER_assume(k > -2 && k < 10);
  int c[m][k];
  unsigned u = nondet_unsigned();
  int d[u];
  int e[(int)u];
  long z = 0;
  char f[z];
#pragma CPROVER check push
#pragma CPROVER check disable "bounds"
  int g[n];
#pragma CPROVER check pop
  return 0;
}
