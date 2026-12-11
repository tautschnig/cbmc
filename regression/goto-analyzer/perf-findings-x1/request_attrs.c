#include <pwd.h>

struct attrs;

struct request
{
  struct attrs *attrs;
  const char *user;
};

struct attr *find_attr(struct attrs *attrs, const char *name);
void report(struct attrs *attrs);

// looks up the requester
static int is_owner(struct request *req, const char *owner)
{
  struct passwd *pw = getpwnam(req->user);
  return pw != 0 && pw->pw_name[0] == owner[0];
}

// a test of a request attribute before the loops is no cache of the
// lookups in the loops
int get_items(struct request *req, int n, const char **owners)
{
  int owned = 0;
  struct attr *ids = find_attr(req->attrs, "item-ids");
  if(ids != 0)
  {
    for(int i = 0; i < n; i++)
      owned += is_owner(req, owners[i]);
    return owned;
  }
  report(req->attrs);
  for(int i = 0; i < n; i++)
    owned += is_owner(req, owners[i]);
  return owned;
}

// a loop bound that the gating takes for constants (a count read through a
// global pointer) is not a small constant: items grow at run time
struct list
{
  int num;
  const char *owners[64];
};

static struct list all_items;
static struct list *items;

void add_item(const char *owner)
{
  items = &all_items;
  if(all_items.num < 64)
    all_items.owners[all_items.num++] = owner;
}

static int list_count(const struct list *l)
{
  return l->num;
}

int get_counted(struct request *req)
{
  int owned = 0;
  int n = list_count(items);
  for(int i = 0; i < n; i++)
    owned += is_owner(req, items->owners[i]);
  return owned;
}
