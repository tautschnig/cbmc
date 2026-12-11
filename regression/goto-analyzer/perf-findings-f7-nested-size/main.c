// F7 for an inner counted loop over a size in memory that a call of the
// outer loop grows (`for(j = 0; j < s->n; ++j)`), and negative controls
// in which the size does not accumulate over the outer loop's iterations.

struct set
{
  int n;
  int items[100000];
};

static void add(struct set *s, int x)
{
  s->items[s->n] = x;
  s->n++;
}

// Positive: each key is compared with all keys kept so far, then kept
// (libxml2's check for duplicate key-sequences of xs:unique).
int unique(struct set *s, const int *keys, int count)
{
  for(int i = 0; i < count; ++i)
  {
    for(int j = 0; j < s->n; ++j)
      if(s->items[j] == keys[i])
        return 0;
    add(s, keys[i]);
  }
  return 1;
}

// The loop also increments the size in its own code (PCRE's compile_branch
// counts names, and so do the calls it makes): growth too.
int unique_reserved(struct set *s, const int *keys, int count)
{
  for(int i = 0; i < count; ++i)
  {
    for(int j = 0; j < s->n; ++j)
      if(s->items[j] == keys[i])
        return 0;
    add(s, keys[i]);
    s->items[s->n] = -keys[i];
    s->n++;
  }
  return 1;
}

// The callee sets the size to 0 and then counts up (Tcl's parser
// initialises the word count of each command): it does not accumulate.
static void parse_one(struct set *s, const int *words, int count)
{
  s->n = 0;
  for(int k = 0; k < count; ++k)
    add(s, words[k]);
}

int words(struct set *s, const int *words, int count)
{
  int total = 0;
  for(int i = 0; i < count; ++i)
  {
    parse_one(s, words + i, count - i);
    for(int j = 0; j < s->n; ++j)
      total += s->items[j];
  }
  return total;
}

static void clear(struct set *s)
{
  s->n = 0;
}

// Negative: another call of the loop resets the size (jemalloc's purge
// batches).
int batches(struct set *s, const int *keys, int count)
{
  int total = 0;
  for(int i = 0; i < count; ++i)
  {
    clear(s);
    add(s, keys[i]);
    for(int j = 0; j < s->n; ++j)
      total += s->items[j];
  }
  return total;
}

// Negative: the loop's own code resets the size (grep's dfastate).
int groups(struct set *s, const int *keys, int count)
{
  int total = 0;
  for(int i = 0; i < count; ++i)
  {
    s->n = 0;
    add(s, keys[i]);
    for(int j = 0; j < s->n; ++j)
      total += s->items[j];
  }
  return total;
}
