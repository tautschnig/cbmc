// F6: an inner loop that does not stop at a match selects from the items
// (a join of two collections). Breadth triage B found none of 20 such
// findings to be a large saving, so the size gating does not call them
// large: unknown instead. A library (no main): the parameters of the
// exported functions are input.

struct section
{
  struct section *next;
};

struct symbol
{
  int scn;
};

// Selection: each section selects its symbols (binutils'
// handle_debugs_section).
void sections_of(
  struct section *sections,
  struct symbol *symbols,
  struct section **owner,
  unsigned count)
{
  int num = 1;
  for(struct section *s = sections; s; s = s->next)
  {
    for(unsigned i = 0; i < count; i++)
    {
      if(symbols[i].scn == num)
        owner[i] = s;
    }
    num++;
  }
}

// Search: each key is searched for and the inner loop stops at a match.
int count_known(const int *keys, int n, const int *items, int m)
{
  int c = 0;
  for(int i = 0; i < n; i++)
    for(int j = 0; j < m; j++)
      if(items[j] == keys[i])
      {
        c++;
        break;
      }
  return c;
}
