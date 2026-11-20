// Linear search for a key in an array of N elements: the number of steps is
// linear in N, maximal when the key is not present.
int nondet_int(void);

int main()
{
  int a[N];
  for(int i = 0; i < N; ++i)
    a[i] = nondet_int();
  int key = nondet_int();
  for(int i = 0; i < N; ++i)
  {
    if(a[i] == key)
      return i;
  }
  return -1;
}
