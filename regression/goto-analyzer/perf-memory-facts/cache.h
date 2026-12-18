// a cache of a library, used by its clients
struct item
{
  struct item *next;
  void *data;
};

struct cache
{
  struct item *items;
  int count;
  int max;
};

struct item *item_new(void *data);
void cache_add(struct cache *c, struct item *it);
void cache_remove(struct cache *c, struct item *it);
void cache_destroy(struct cache *c);
