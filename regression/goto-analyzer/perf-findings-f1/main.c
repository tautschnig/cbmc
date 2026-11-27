int printf(const char *format, ...);

// Positive: the loop keeps searching after the result is fixed.
int contains(const int *a, int n, int x)
{
  int found = 0;
  for(int i = 0; i < n; i++)
    if(a[i] == x)
      found = 1;
  return found;
}

// Positive, two flags: break when both are set.
int both(const int *a, int n, int x, int y)
{
  int has_x = 0, has_y = 0;
  for(int i = 0; i < n; i++)
  {
    if(a[i] == x)
      has_x = 1;
    if(a[i] == y)
      has_y = 1;
  }
  return has_x && has_y;
}

// Negative: already breaks.
int contains_break(const int *a, int n, int x)
{
  int found = 0;
  for(int i = 0; i < n; i++)
    if(a[i] == x)
    {
      found = 1;
      break;
    }
  return found;
}

// Negative: the flag is read by the loop condition.
int contains_condition(const int *a, int n, int x)
{
  int found = 0;
  for(int i = 0; i < n && !found; i++)
    if(a[i] == x)
      found = 1;
  return found;
}

// Negative: side effects after the result is found.
int contains_print(const int *a, int n, int x)
{
  int found = 0;
  for(int i = 0; i < n; i++)
  {
    if(a[i] == x)
      found = 1;
    printf("%d\n", a[i]);
  }
  return found;
}

// Negative: the loop also computes the last position.
int last_position(const int *a, int n, int x)
{
  int found = 0, position = -1;
  for(int i = 0; i < n; i++)
    if(a[i] == x)
    {
      found = 1;
      position = i;
    }
  return found ? position : -1;
}

// Negative: the loop index is used after the loop.
int index_used(const int *a, int n, int x)
{
  int found = 0;
  int i;
  for(i = 0; i < n; i++)
    if(a[i] == x)
      found = 1;
  return found + i;
}

// Negative: the flag is not monotone.
int toggles(const int *a, int n)
{
  int state = 0;
  for(int i = 0; i < n; i++)
  {
    if(a[i] == 1)
      state = 1;
    if(a[i] == 2)
      state = 0;
  }
  return state;
}

int main(void)
{
  return 0;
}

// Negative: a later iteration may return a different result.
int validate(const int *a, int n)
{
  int any = 0;
  for(int i = 0; i < n; i++)
  {
    if(a[i] < 0)
      return 0;
    if(a[i] > 0)
      any = 1;
  }
  return any;
}

// Negative: a constant, small number of iterations.
int small_table(const int *a, int x)
{
  int found = 0;
  for(int i = 0; i < 8; i++)
    if(a[i] == x)
      found = 1;
  return found;
}
