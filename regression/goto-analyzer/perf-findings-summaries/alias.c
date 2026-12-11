// libxml2 and libxslt define their functions as `name__internal_alias` and
// export `name` as an alias, which has no body in the goto program: calls
// of `name` use the summary of `name__internal_alias`.
int lookup__internal_alias(const int *a, int n, int key)
{
  for(int i = 0; i < n; ++i)
    if(a[i] == key)
      return i;
  return -1;
}

int lookup(const int *a, int n, int key);

int count(const int *a, int n, const int *keys, int m)
{
  int c = 0;
  for(int j = 0; j < m; ++j)
    if(lookup(a, n, keys[j]) >= 0)
      ++c;
  return c;
}
