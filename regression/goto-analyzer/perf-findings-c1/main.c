// Critical sections (class C1): expensive work under a global lock, I/O
// under a lock, a loop under a lock, a short region, per-object locks, a
// lock wrapper, a trylock and a lock taken in every iteration of a loop.
// The declarations stand in for <pthread.h>, <stdlib.h> and <unistd.h>.

typedef __typeof__(sizeof(int)) size_t;
typedef struct
{
  int opaque;
} pthread_mutex_t;
typedef struct
{
  int opaque;
} pthread_rwlock_t;

int pthread_mutex_lock(pthread_mutex_t *);
int pthread_mutex_trylock(pthread_mutex_t *);
int pthread_mutex_unlock(pthread_mutex_t *);
int pthread_rwlock_rdlock(pthread_rwlock_t *);
int pthread_rwlock_unlock(pthread_rwlock_t *);
long write(int, const void *, size_t);
void *malloc(size_t);
void free(void *);
void *memcpy(void *, const void *, size_t);

pthread_mutex_t table_lock;
pthread_mutex_t stats_lock;
pthread_rwlock_t config_lock;
int table[1024];
long requests;
int config;

// a loop bounded by the input under a global lock
int sum_table(int n)
{
  int sum = 0;
  pthread_mutex_lock(&table_lock);
  for(int i = 0; i < n; ++i)
    sum += table[i & 1023];
  pthread_mutex_unlock(&table_lock);
  return sum;
}

// I/O and allocation under a global lock
void log_request(int fd, const char *message, size_t length)
{
  pthread_mutex_lock(&stats_lock);
  ++requests;
  char *copy = malloc(length);
  memcpy(copy, message, length);
  write(fd, copy, length);
  free(copy);
  pthread_mutex_unlock(&stats_lock);
}

// a short region: one update of a shared counter
void count_request(void)
{
  pthread_mutex_lock(&stats_lock);
  ++requests;
  pthread_mutex_unlock(&stats_lock);
}

struct queue
{
  pthread_mutex_t lock;
  int items[64];
  int size;
};

// a lock per object, with a loop over the object's items
int queue_sum(struct queue *q)
{
  int sum = 0;
  pthread_mutex_lock(&q->lock);
  for(int i = 0; i < q->size; ++i)
    sum += q->items[i & 63];
  pthread_mutex_unlock(&q->lock);
  return sum;
}

// lock wrappers, and I/O under the wrapped lock
static void lock_table(void)
{
  pthread_mutex_lock(&table_lock);
}

static void unlock_table(void)
{
  pthread_mutex_unlock(&table_lock);
}

void dump_table(int fd)
{
  lock_table();
  write(fd, table, sizeof(table));
  unlock_table();
}

// a trylock: the region starts only on the success edge
int try_flush(int fd)
{
  if(pthread_mutex_trylock(&stats_lock) != 0)
    return -1;
  write(fd, &requests, sizeof(requests));
  pthread_mutex_unlock(&stats_lock);
  return 0;
}

// the lock is acquired and released in every iteration
void count_all(int n)
{
  for(int i = 0; i < n; ++i)
  {
    pthread_mutex_lock(&stats_lock);
    ++requests;
    pthread_mutex_unlock(&stats_lock);
  }
}

// a read lock around a read
int read_config(void)
{
  pthread_rwlock_rdlock(&config_lock);
  int value = config;
  pthread_rwlock_unlock(&config_lock);
  return value;
}

int main(int argc, char **argv)
{
  struct queue q;
  q.size = argc;
  log_request(1, argv[0], 4);
  count_request();
  dump_table(1);
  try_flush(1);
  count_all(argc);
  return sum_table(argc) + queue_sum(&q) + read_config();
}
