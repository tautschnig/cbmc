#include <stdlib.h>

// Intrusive lists whose elements are removed through the node alone, as in
// the first RT pilot: syslog-ng's ivykis lists (a DNS cache whose entries
// unlink themselves in the hash table's destroy function, a queue of calls
// to the main thread, a timer wheel).

typedef struct _GHashTable GHashTable;
GHashTable *g_hash_table_new_full(
  void *hash,
  void *equal,
  void (*key_destroy)(void *),
  void (*value_destroy)(void *));
void g_hash_table_replace(GHashTable *table, void *key, void *value);
int g_hash_table_remove(GHashTable *table, const void *key);
unsigned g_hash_table_size(GHashTable *table);
int epoll_wait(int epfd, void *events, int maxevents, int timeout);
int event_add_handler(int fd, void (*handler)(int));

// ivykis' iv_list.h
struct iv_list_head
{
  struct iv_list_head *next;
  struct iv_list_head *prev;
};

static inline void
iv_list_add(struct iv_list_head *lh, struct iv_list_head *head)
{
  lh->next = head->next;
  lh->prev = head;
  head->next->prev = lh;
  head->next = lh;
}

static inline void iv_list_del(struct iv_list_head *lh)
{
  lh->prev->next = lh->next;
  lh->next->prev = lh->prev;
  lh->prev = NULL;
  lh->next = NULL;
}

static inline void iv_list_del_init(struct iv_list_head *lh)
{
  lh->prev->next = lh->next;
  lh->next->prev = lh->prev;
  lh->next = lh;
  lh->prev = lh;
}

// a DNS cache (syslog-ng's dnscache.c): the entries are linked into
// cache_list and removed in the hash table's value destroy function
struct dns_entry
{
  struct iv_list_head list;
  long key;
  char *hostname;
};
struct dns_cache
{
  GHashTable *cache;
  struct iv_list_head cache_list; // negative: unlinked in dns_entry_free
  int size;
};
struct dns_cache *the_cache;

static void dns_entry_free(void *p)
{
  struct dns_entry *e = p;
  iv_list_del(&e->list);
  free(e->hostname);
  free(e);
}

static void dns_cache_store(struct dns_cache *self, long key)
{
  struct dns_entry *entry = malloc(sizeof(struct dns_entry));
  entry->key = key;
  entry->hostname = NULL;
  iv_list_add(&entry->list, &self->cache_list);
  g_hash_table_replace(self->cache, &entry->key, entry);
  if(g_hash_table_size(self->cache) > self->size)
  {
    struct dns_entry *oldest = (struct dns_entry *)self->cache_list.next;
    g_hash_table_remove(self->cache, &oldest->key);
  }
}

// calls handed to the main thread (syslog-ng's mainloop-call.c)
struct call_site
{
  struct iv_list_head list;
  void *(*func)(void *);
  void *data;
};
struct iv_list_head task_queue; // negative: unlinked by the handler
struct iv_event
{
  void (*handler)(void *);
};
struct iv_event task_posted;

static void main_loop_call(struct call_site *site)
{
  iv_list_add(&site->list, &task_queue);
}

static void main_loop_call_handler(void *data)
{
  while(task_queue.next != &task_queue)
  {
    struct call_site *site = (struct call_site *)task_queue.next;
    iv_list_del_init(&site->list);
    site->func(site->data);
  }
}

// a timer wheel (syslog-ng's timerwheel.c): entries are added and unlinked
// through functions that get the slot and the entry
struct tw_entry
{
  struct iv_list_head list;
  long target;
};
struct tw_level
{
  struct iv_list_head slots[64]; // negative: unlinked by tw_entry_unlink
};
struct tw_level *the_level;

void tw_entry_add(struct iv_list_head *head, struct tw_entry *entry)
{
  iv_list_add(&entry->list, head);
}

void tw_entry_unlink(struct tw_entry *entry)
{
  iv_list_del_init(&entry->list);
}

static void timer_wheel_add(struct tw_entry *entry)
{
  tw_entry_add(&the_level->slots[entry->target & 63], entry);
}

static void timer_wheel_expire(long now)
{
  struct iv_list_head *head = &the_level->slots[now & 63];
  while(head->next != head)
  {
    struct tw_entry *entry = (struct tw_entry *)head->next;
    tw_entry_unlink(entry);
    free(entry);
  }
}

// a log of the same list type whose entries are never unlinked
struct log_record
{
  struct iv_list_head link;
  long id;
};
struct iv_list_head audit_log; // RT-ins: nothing unlinks log_record.link

static void on_request(int fd)
{
  dns_cache_store(the_cache, fd);
  struct call_site *site = malloc(sizeof(struct call_site));
  main_loop_call(site);
  struct tw_entry *entry = malloc(sizeof(struct tw_entry));
  entry->target = fd;
  timer_wheel_add(entry);
  timer_wheel_expire(fd);
  struct log_record *r = malloc(sizeof(struct log_record));
  r->id = fd;
  iv_list_add(&r->link, &audit_log);
}

int main(void)
{
  the_cache = calloc(1, sizeof(struct dns_cache));
  the_cache->cache = g_hash_table_new_full(0, 0, 0, dns_entry_free);
  the_cache->size = 1000;
  the_level = calloc(1, sizeof(struct tw_level));
  task_posted.handler = main_loop_call_handler;
  event_add_handler(0, on_request);
  char events[64];
  while(epoll_wait(0, events, 16, -1) >= 0)
  {
  }
  return 0;
}
