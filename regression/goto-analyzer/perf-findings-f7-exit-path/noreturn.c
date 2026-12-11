// Growths on a path that ends in a call of a user function declared
// noreturn (git's die(), declared with NORETURN) run once. goto-cc puts
// the noreturn flag of both spellings on the return type.

struct set
{
  int *items;
  int size;
};

__attribute__((noreturn)) void die(const char *message);
_Noreturn void fatal(int code);
void warn(const char *message);

static int set_find(struct set *s, int x)
{
  for(int i = 0; i < s->size; ++i)
    if(s->items[i] == x)
      return 1;
  return 0;
}

static void set_add(struct set *s, int x)
{
  if(!set_find(s, x))
    s->items[s->size++] = x;
}

// Negative: the growth is followed by die().
void check_die(struct set *s, const int *v, int n)
{
  for(int i = 0; i < n; ++i)
  {
    if(v[i] < 0)
    {
      set_add(s, v[i]);
      die("negative value");
    }
    set_find(s, v[i]);
  }
}

// Negative: the growth is followed by fatal().
void check_fatal(struct set *s, const int *v, int n)
{
  for(int i = 0; i < n; ++i)
  {
    if(v[i] < 0)
    {
      set_add(s, v[i]);
      fatal(1);
    }
    set_find(s, v[i]);
  }
}

// Positive: warn() returns, so the loop goes on growing the set.
void check_warn(struct set *s, const int *v, int n)
{
  for(int i = 0; i < n; ++i)
  {
    if(v[i] < 0)
    {
      set_add(s, v[i]);
      warn("negative value");
    }
    set_find(s, v[i]);
  }
}
