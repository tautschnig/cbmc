// Binary search over a sorted array of N elements: the search loop runs
// bit_width(N) times in the worst case. The steps counter would be dominated
// by the loop that sets up the input, so the per-loop counter is maximised.
int nondet_int(void);

int main()
{
  int a[N];
  for(int i = 0; i < N; ++i)
  {
    a[i] = nondet_int();
    if(i > 0)
      __CPROVER_assume(a[i - 1] <= a[i]);
  }
  int key = nondet_int();
  int lo = 0, hi = N;
  while(lo < hi)
  {
    int mid = lo + (hi - lo) / 2;
    if(a[mid] < key)
      lo = mid + 1;
    else
      hi = mid;
  }
  return lo;
}
