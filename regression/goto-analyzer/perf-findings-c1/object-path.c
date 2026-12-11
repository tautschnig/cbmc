// Global locks on per-object paths (C1h). GLib's g_signal_handlers_destroy()
// takes the global signal lock for every object that g_object_unref()
// finalises, looks the object's handlers up and, for most objects, finds
// none; CUPS's _cupsStrFree() takes the global string pool lock for every
// string of every IPP message that ippDelete() frees. Such regions run once
// or more per object, so the client packages that call the lifetime
// functions in loops (object-path.tsv) count once more. Regions whose
// acquisition is conditional, that do not close, that use a per-object lock
// or that no lifetime function reaches are not on a per-object path.

typedef __typeof__(sizeof(int)) size_t;
typedef struct
{
  int opaque;
} pthread_mutex_t;

int pthread_mutex_lock(pthread_mutex_t *);
int pthread_mutex_unlock(pthread_mutex_t *);
void free(void *);
void *malloc(size_t);
void *g_hash_table_lookup(void *table, const void *key);
void g_hash_table_remove(void *table, const void *key);
void g_return_if_fail_warning(const char *, const char *, const char *);
void log_message(const char *);

struct handler
{
  struct handler *next;
  void *closure;
};

struct object
{
  int ref_count;
  int registered;
  pthread_mutex_t lock;
  struct handler *handlers;
};

static pthread_mutex_t signal_mutex;
static void *handler_table;

// GLib: the lock on every path (after an argument check that reports an
// error), a lookup, and nothing more for an object without handlers
void handlers_destroy(struct object *instance)
{
  if(instance == 0)
  {
    g_return_if_fail_warning("GLib", "handlers_destroy", "instance != NULL");
    return;
  }
  pthread_mutex_lock(&signal_mutex);
  struct handler *list = g_hash_table_lookup(handler_table, instance);
  if(list)
  {
    g_hash_table_remove(handler_table, instance);
    while(list)
    {
      struct handler *h = list;
      list = h->next;
      free(h->closure);
      free(h);
    }
  }
  pthread_mutex_unlock(&signal_mutex);
}

// the last reference: a condition on the count, which every object meets
// once
void object_unref(struct object *object)
{
  if(--object->ref_count > 0)
    return;
  handlers_destroy(object);
  free(object);
}

// CUPS: a short region (no expensive work) in a free function called by a
// delete function, after null tests of the argument and of the pool, which
// exists once a string was allocated
static pthread_mutex_t pool_mutex;
static int pool_refs[64];
static int *pool;

static void str_free(const char *s)
{
  if(!s)
    return;
  if(!pool)
    return;
  pthread_mutex_lock(&pool_mutex);
  pool_refs[(size_t)s % 64]--;
  pthread_mutex_unlock(&pool_mutex);
}

struct message
{
  const char *name;
  const char *value;
};

void msgDelete(struct message *m)
{
  str_free(m->name);
  str_free(m->value);
  free(m);
}

// negative: the lock only for registered objects
static pthread_mutex_t registry_mutex;
static int registered_objects;

void item_free(struct object *item)
{
  if(item->registered)
  {
    pthread_mutex_lock(&registry_mutex);
    registered_objects--;
    pthread_mutex_unlock(&registry_mutex);
  }
  free(item);
}

// negative: the lock only when a global flag is set
static pthread_mutex_t trace_mutex;
static int tracing;
static int traced_frees;

void trace_free(void *p)
{
  if(!tracing)
    return;
  pthread_mutex_lock(&trace_mutex);
  traced_frees++;
  pthread_mutex_unlock(&trace_mutex);
  free(p);
}

// negative: the same short region on a path that no lifetime function
// reaches, which client packages also call in a loop
static pthread_mutex_t count_mutex;
static int lookups;

int lookup_count(void)
{
  pthread_mutex_lock(&count_mutex);
  int n = lookups++;
  pthread_mutex_unlock(&count_mutex);
  return n;
}

// negative: a region that returns with the lock held on one path
static pthread_mutex_t connection_mutex;
static int connections;

void connection_free(struct object *c)
{
  pthread_mutex_lock(&connection_mutex);
  if(c->registered)
    return;
  connections--;
  pthread_mutex_unlock(&connection_mutex);
}

// negative: a per-object lock on a lifetime path
void object_release(struct object *o)
{
  pthread_mutex_lock(&o->lock);
  o->ref_count--;
  pthread_mutex_unlock(&o->lock);
}

// an object path whose empty side still does work: no emptiness test
static pthread_mutex_t watch_mutex;
static void *watch_table;

void watches_destroy(struct object *instance)
{
  pthread_mutex_lock(&watch_mutex);
  struct handler *list = g_hash_table_lookup(watch_table, instance);
  if(list)
    free(list);
  else
    log_message("no watches");
  pthread_mutex_unlock(&watch_mutex);
}
