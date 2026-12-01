// Frequency hints of a library (no main: functions with external linkage
// are entry points): a global lock on a per-item path, initialisation-only
// code, a once-guard, callbacks of the caller's choosing and a library's
// network calls under a lock.

typedef struct
{
  int opaque;
} pthread_mutex_t;

int pthread_mutex_lock(pthread_mutex_t *);
int pthread_mutex_unlock(pthread_mutex_t *);
void *malloc(unsigned long);
long write(int, const void *, unsigned long);
void *PQexec(void *connection, const char *query);
void g_hash_table_foreach(
  void *table,
  void (*function)(void *, void *, void *),
  void *data);

static pthread_mutex_t registry_lock;
static int counters[64];

// a global lock taken for every item: process_all calls account in a loop
static void account(int item)
{
  pthread_mutex_lock(&registry_lock);
  for(int i = 0; i < item; ++i)
    counters[i % 64]++;
  pthread_mutex_unlock(&registry_lock);
}

void process_all(int *items, int n)
{
  for(int i = 0; i < n; ++i)
    account(items[i]);
}

// only called during initialisation: ranked down
static pthread_mutex_t init_lock;

static void load_tables(void)
{
  pthread_mutex_lock(&init_lock);
  write(1, "tables", 6);
  pthread_mutex_unlock(&init_lock);
}

void library_init(void)
{
  load_tables();
}

// double-checked lazy initialisation: ranked down
static void *cache;

void *get_cache(void)
{
  if(cache == 0)
  {
    pthread_mutex_lock(&init_lock);
    if(cache == 0)
      cache = malloc(100);
    pthread_mutex_unlock(&init_lock);
  }
  return cache;
}

// callbacks of the caller's choosing under a global lock
static pthread_mutex_t hook_lock;

void run_hook(void (*hook)(void *), void *data)
{
  pthread_mutex_lock(&hook_lock);
  hook(data);
  pthread_mutex_unlock(&hook_lock);
}

struct listener
{
  void (*notify)(int);
};

void notify(struct listener *listener, int event)
{
  pthread_mutex_lock(&hook_lock);
  listener->notify(event);
  pthread_mutex_unlock(&hook_lock);
}

void for_each(void *table, void (*function)(void *, void *, void *))
{
  pthread_mutex_lock(&hook_lock);
  g_hash_table_foreach(table, function, 0);
  pthread_mutex_unlock(&hook_lock);
}

// a network round trip under a global lock
static pthread_mutex_t connection_lock;

void *query(void *connection, const char *text)
{
  pthread_mutex_lock(&connection_lock);
  void *result = PQexec(connection, text);
  pthread_mutex_unlock(&connection_lock);
  return result;
}
