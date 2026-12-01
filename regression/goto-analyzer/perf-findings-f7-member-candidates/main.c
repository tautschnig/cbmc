// Calls through function pointers stored in struct members: the candidates
// are the functions the program stores in the member, not all functions of
// the pointer's type (as libarchive's format readers, registered through a
// function that stores its parameters).
struct archive;

struct format
{
  int (*read_data)(struct archive *);
};

struct archive
{
  struct format *format;
  int *entries;
  int nentries;
};

// Searches the entries and appends one: walks and grows a->nentries.
static int add_entry(struct archive *a)
{
  for(int i = 0; i < a->nentries; ++i)
    if(a->entries[i] == 1)
      return 0;
  a->entries[a->nentries++] = 1;
  return 0;
}

static int read_zip(struct archive *a)
{
  return a->entries != 0;
}

static int read_tar(struct archive *a)
{
  return a->format != 0;
}

static void
register_format(struct archive *a, int (*read_data)(struct archive *))
{
  a->format->read_data = read_data;
}

static void
register_format_twice(struct archive *a, int (*read_data)(struct archive *))
{
  register_format(a, read_data);
}

void setup(struct archive *a)
{
  register_format(a, read_zip);
  register_format_twice(a, read_tar);
}

// Negative: the readers stored in `read_data` neither walk nor grow, although
// add_entry has the same type (its address is taken below).
void read_all(struct archive *a, int n)
{
  for(int i = 0; i < n; ++i)
    a->format->read_data(a);
}

// Positive: a table of operations whose `add` member holds add_entry.
struct ops
{
  int (*add)(struct archive *);
};

static const struct ops entry_ops = {add_entry};

const struct ops *get_ops(void)
{
  return &entry_ops;
}

void add_all(struct archive *a, const struct ops *ops, int n)
{
  for(int i = 0; i < n; ++i)
    ops->add(a);
}

// Positive: a member that also holds pointers of unknown origin falls back to
// the candidates chosen by type.
struct hook
{
  int (*run)(struct archive *);
};

int (*lookup_hook(int k))(struct archive *);

void hook_all(struct archive *a, struct hook *h, int n)
{
  h->run = lookup_hook(n);
  for(int i = 0; i < n; ++i)
    h->run(a);
}

// Negative: a member that holds the callbacks that clients pass to an entry
// point of the library (set_closer is not called in the program): the call
// has no candidates, although add_entry has the same type.
struct client
{
  int (*closer)(struct archive *);
};

static struct client the_client;

void set_closer(int (*closer)(struct archive *))
{
  the_client.closer = closer;
}

void close_all(struct archive *a, int n)
{
  for(int i = 0; i < n; ++i)
    the_client.closer(a);
}
