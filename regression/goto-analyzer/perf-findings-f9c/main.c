#include <stdlib.h>
#include <string.h>

// GLib's arrays and lists, declared here (the functions have no body in
// the model; the analysis knows them by name)
typedef struct _GPtrArray
{
  void **pdata;
  unsigned len;
} GPtrArray;
typedef struct _GList
{
  void *data;
  struct _GList *next;
  struct _GList *prev;
} GList;
typedef struct _GString
{
  char *str;
  unsigned long len;
  unsigned long allocated_len;
} GString;

int g_ptr_array_remove(GPtrArray *array, void *data);
void *g_ptr_array_remove_index(GPtrArray *array, unsigned index);
void *g_ptr_array_remove_index_fast(GPtrArray *array, unsigned index);
GList *g_list_remove(GList *list, const void *data);
GString *g_string_erase(GString *string, long pos, long len);

struct item
{
  int id;
};

// Positive: one search and shift of the array per item to remove
void remove_items(GPtrArray *array, struct item **items, int n)
{
  for(int i = 0; i < n; i++)
    g_ptr_array_remove(array, items[i]);
}

// Positive: a removal at the front per item
int drain(GPtrArray *queue)
{
  int sum = 0;
  while(queue->len > 0)
  {
    struct item *it = g_ptr_array_remove_index(queue, 0);
    sum += it->id;
  }
  return sum;
}

// Negative: the last item, and a removal that moves the last item into the
// gap
int drain_from_end(GPtrArray *queue)
{
  int sum = 0;
  while(queue->len > 0)
  {
    struct item *it = g_ptr_array_remove_index(queue, queue->len - 1);
    sum += it->id;
  }
  while(queue->len > 0)
  {
    struct item *it = g_ptr_array_remove_index_fast(queue, 0);
    sum += it->id;
  }
  return sum;
}

int parse_record(const char *buf, size_t len);

// Positive: the consumed record is removed by moving the rest of the buffer
// to its start
size_t consume(char *buf, size_t len)
{
  size_t records = 0;
  while(len > 0)
  {
    int n = parse_record(buf, len);
    if(n <= 0 || (size_t)n > len)
      break;
    memmove(buf, buf + n, len - n);
    len -= n;
    ++records;
  }
  return records;
}

// Negative: a copy from another buffer
void refill(char *buf, const char *other, size_t len, int rounds)
{
  for(int i = 0; i < rounds; i++)
    memmove(buf, other, len);
}

// Positive: a line removed from the front of a text per iteration
int lines(GString *text)
{
  int count = 0;
  while(text->len > 0)
  {
    char *nl = strchr(text->str, '\n');
    if(nl == NULL)
      break;
    g_string_erase(text, 0, nl - text->str + 1);
    ++count;
  }
  return count;
}

static GList *registry;

// unlinks the item from the registry: a search from the registry's head
static void item_free(struct item *it)
{
  registry = g_list_remove(registry, it);
  free(it);
}

// Positive: teardown of another list, each item unlinked from the registry
// by a search
void free_all(GList *items)
{
  for(GList *l = items; l != NULL; l = l->next)
    item_free(l->data);
}

// Negative: the head's own item, found at once
void clear_registry(void)
{
  while(registry != NULL)
    registry = g_list_remove(registry, registry->data);
}

struct pending_queue
{
  int pending[8];
  unsigned char n_pending;
};

// Small with the size gating: the queue is an array of 8 items (frr's
// gm_t_expire)
void expire(struct pending_queue *q)
{
  while(q->n_pending)
  {
    q->n_pending--;
    memmove(q->pending, q->pending + 1, q->n_pending * sizeof(q->pending[0]));
  }
}
