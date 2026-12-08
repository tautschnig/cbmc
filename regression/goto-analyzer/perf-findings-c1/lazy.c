// Lazy initialisation per object or key under a global lock: the work
// runs on the miss side of a test of what it fills, so the region is
// scored by its hit path. The shapes are those of CUPS' _cupsLangString
// (a catalogue loaded once per language), gvfs' meta_tree_lookup_by_name
// (a hash table of opened trees), GStreamer's plugin loading (a registry
// lookup and a check of the plugin's module) and libical's built-in time
// zones (a per-zone check before the lock). Early exits on errors and
// empty queues are not cache tests.

typedef __typeof__(sizeof(int)) size_t;
typedef struct
{
  int opaque;
} pthread_mutex_t;
typedef struct file FILE;

int pthread_mutex_lock(pthread_mutex_t *);
int pthread_mutex_unlock(pthread_mutex_t *);
FILE *fopen(const char *, const char *);
size_t fread(void *, size_t, size_t, FILE *);
int fclose(FILE *);
long write(int, const void *, size_t);
void *malloc(size_t);
void *g_hash_table_lookup(void *table, const void *key);
void g_hash_table_insert(void *table, void *key, void *value);

// CUPS: if(!lang->strings) cups_message_load(lang);
struct language
{
  const char *name;
  char *strings;
};

static pthread_mutex_t lang_mutex;

static void message_load(struct language *lang)
{
  FILE *f = fopen(lang->name, "r");
  lang->strings = malloc(4096);
  fread(lang->strings, 1, 4096, f);
  fclose(f);
}

const char *lang_string(struct language *lang, int message)
{
  pthread_mutex_lock(&lang_mutex);
  if(!lang->strings)
    message_load(lang);
  const char *s = lang->strings + message;
  pthread_mutex_unlock(&lang_mutex);
  return s;
}

// gvfs: a hit returns before the open and the insert
struct tree
{
  int for_write;
  int fd;
};

static pthread_mutex_t cached_trees_lock;
static void *cached_trees;

struct tree *tree_lookup(const char *name, int for_write)
{
  pthread_mutex_lock(&cached_trees_lock);
  struct tree *tree = g_hash_table_lookup(cached_trees, name);
  if(tree && tree->for_write == for_write)
  {
    pthread_mutex_unlock(&cached_trees_lock);
    return tree;
  }
  tree = malloc(sizeof(struct tree));
  FILE *f = fopen(name, "r");
  fread(tree, sizeof(struct tree), 1, f);
  g_hash_table_insert(cached_trees, (void *)name, tree);
  pthread_mutex_unlock(&cached_trees_lock);
  return tree;
}

// GStreamer: the plugin is in the registry and already loaded
struct plugin
{
  void *module;
};

void *registry_lookup(void *registry, const char *filename);
void registry_add(void *registry, struct plugin *plugin);
void *module_open(const char *filename);
static pthread_mutex_t loading_mutex;

struct plugin *plugin_load(void *registry, const char *filename)
{
  pthread_mutex_lock(&loading_mutex);
  struct plugin *plugin = registry_lookup(registry, filename);
  if(plugin)
  {
    if(plugin->module)
    {
      pthread_mutex_unlock(&loading_mutex);
      return plugin;
    }
  }
  else
  {
    plugin = malloc(sizeof(struct plugin));
    registry_add(registry, plugin);
  }
  FILE *f = fopen(filename, "r");
  fclose(f);
  plugin->module = module_open(filename);
  pthread_mutex_unlock(&loading_mutex);
  return plugin;
}

// libical: a per-zone check before the lock, and again under it
struct zone
{
  const char *location;
  void *component;
};

static pthread_mutex_t builtin_mutex;

static void load_builtin(struct zone *zone)
{
  if(zone->component)
    return;
  pthread_mutex_lock(&builtin_mutex);
  if(zone->component)
  {
    pthread_mutex_unlock(&builtin_mutex);
    return;
  }
  FILE *f = fopen(zone->location, "r");
  zone->component = malloc(64);
  fread(zone->component, 64, 1, f);
  fclose(f);
  pthread_mutex_unlock(&builtin_mutex);
}

void *zone_component(struct zone *zone)
{
  load_builtin(zone);
  return zone->component;
}

// libical's UTC-offset lookup: the zone is loaded in a callee, once
static pthread_mutex_t changes_mutex;

int utc_offset(struct zone *zone)
{
  pthread_mutex_lock(&changes_mutex);
  load_builtin(zone);
  int offset = ((int *)zone->component)[0];
  pthread_mutex_unlock(&changes_mutex);
  return offset;
}

// not cache tests: an early exit on an empty queue, and on a closed log
struct queue
{
  int items;
  int fd;
};

static pthread_mutex_t queue_lock;
static int log_fd = -1;

void queue_flush(struct queue *q)
{
  pthread_mutex_lock(&queue_lock);
  if(!q->items)
  {
    pthread_mutex_unlock(&queue_lock);
    return;
  }
  write(q->fd, q, sizeof(*q));
  q->items = 0;
  pthread_mutex_unlock(&queue_lock);
}

void log_text(const char *text, size_t n)
{
  pthread_mutex_lock(&queue_lock);
  if(log_fd < 0)
  {
    pthread_mutex_unlock(&queue_lock);
    return;
  }
  write(log_fd, text, n);
  pthread_mutex_unlock(&queue_lock);
}
