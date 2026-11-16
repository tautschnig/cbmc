int main()
{
  unsigned n, m, i, j, k, l;
  __CPROVER_assume(n > 0 && n < 5 && m > 0 && m < 5);
  __CPROVER_assume(i < n && j < n && k < m && l < m);
  int a[n][m];
  a[i][k] = 5;
  if(i == j && k == l)
    __CPROVER_assert(a[j][l] == 5, "the element written");
  __CPROVER_assert(a[j][l] == 5, "another element");
  return 0;
}
