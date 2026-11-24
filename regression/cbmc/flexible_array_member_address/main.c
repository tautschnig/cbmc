#include <assert.h>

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

// a GCC extension: initialising the flexible array member of an object with
// static storage duration
static struct filter filter = {.nr = 2, .filters = {[1] = {.type = 1}}};

static const struct filter *const table = &filter;

void check(const struct filter *p)
{
  assert(p->filters[1].type == 1);
}

int main(void)
{
  struct filter *f = &filter;
  assert(f == &filter);
  assert(table == f);
  check(&filter);
  assert(f->nr == 2);
  f->filters[0].subtype = 3;
  assert(filter.filters[0].subtype == 3);
  assert(filter.filters[0].subtype == 2);
  return 0;
}
