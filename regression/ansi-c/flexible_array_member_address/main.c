struct filter_entry
{
  unsigned type;
  unsigned subtype;
};

struct filter
{
  unsigned nr;
  unsigned reserved;
  struct filter_entry filters[];
};

// keyutils 1.6.3, keyctl_watch.c: a GCC extension initialises the flexible
// array member of an object with static storage duration
static struct filter filter = {
  .nr = 0,
  .filters =
    {
      [0] = {.type = 1},
    },
};

static const struct filter *const table = &filter;

unsigned get_type(const struct filter *f)
{
  return f->filters[0].type;
}

int main(void)
{
  struct filter *f = &filter;
  struct filter_entry *t0 = &f->filters[0];
  return get_type(&filter) == t0->type && table == f;
}
