// Critical sections across calls: work in a called function, lock
// wrappers that lock only if threads run (git's grep_lock), a lock that a
// global pointer points to, SQLite's static mutexes, nested per-object
// locks, an error check of pthread_mutex_lock, a condition variable, and a
// spin-then-lock wrapper that calls random() (MySQL bug 38941).

typedef __typeof__(sizeof(int)) size_t;
typedef struct
{
  int opaque;
} pthread_mutex_t;
typedef struct
{
  int opaque;
} pthread_cond_t;
typedef unsigned long pthread_t;
typedef struct sqlite3_mutex sqlite3_mutex;

int pthread_mutex_lock(pthread_mutex_t *);
int pthread_mutex_trylock(pthread_mutex_t *);
int pthread_mutex_unlock(pthread_mutex_t *);
int pthread_cond_wait(pthread_cond_t *, pthread_mutex_t *);
int pthread_create(pthread_t *, const void *, void *(*)(void *), void *);
sqlite3_mutex *sqlite3MutexAlloc(int);
void sqlite3_mutex_enter(sqlite3_mutex *);
void sqlite3_mutex_leave(sqlite3_mutex *);
long write(int, const void *, size_t);
unsigned int sleep(unsigned int);
void *malloc(size_t);
long random(void);

pthread_mutex_t log_lock;
pthread_mutex_t grep_mutex;
pthread_mutex_t queue_lock;
pthread_cond_t queue_ready;
pthread_mutex_t *registry_lock;
int threaded;
int ready;
int pending;

static void flush_log(int fd, const char *text, size_t length)
{
  write(fd, text, length);
}

// the I/O is in a called function
void append_log(int fd, const char *text, size_t length)
{
  pthread_mutex_lock(&log_lock);
  flush_log(fd, text, length);
  pthread_mutex_unlock(&log_lock);
}

static void grep_lock(void)
{
  if(threaded)
    pthread_mutex_lock(&grep_mutex);
}

static void grep_unlock(void)
{
  if(threaded)
    pthread_mutex_unlock(&grep_mutex);
}

// conditional wrappers
void grep_output(const char *line, size_t length)
{
  grep_lock();
  write(1, line, length);
  grep_unlock();
}

// a lock that a global pointer points to, held across a sleep
void registry_wait(void)
{
  pthread_mutex_lock(registry_lock);
  sleep(1);
  pthread_mutex_unlock(registry_lock);
}

// SQLite's static mutexes are allocated once, by number
void *static_alloc(size_t n)
{
  sqlite3_mutex *mutex = sqlite3MutexAlloc(2);
  sqlite3_mutex_enter(mutex);
  void *p = malloc(n);
  sqlite3_mutex_leave(mutex);
  return p;
}

struct account
{
  pthread_mutex_t lock;
  long balance;
};

// nested per-object locks
void transfer(struct account *from, struct account *to, long amount)
{
  pthread_mutex_lock(&from->lock);
  pthread_mutex_lock(&to->lock);
  from->balance -= amount;
  to->balance += amount;
  pthread_mutex_unlock(&to->lock);
  pthread_mutex_unlock(&from->lock);
}

// the error path returns without the lock
int checked_append(int fd, const char *text, size_t length)
{
  if(pthread_mutex_lock(&log_lock) != 0)
    return -1;
  write(fd, text, length);
  pthread_mutex_unlock(&log_lock);
  return 0;
}

// waiting on a condition variable releases the lock
int take(void)
{
  pthread_mutex_lock(&queue_lock);
  while(!ready)
    pthread_cond_wait(&queue_ready, &queue_lock);
  int item = pending--;
  pthread_mutex_unlock(&queue_lock);
  return item;
}

typedef struct
{
  pthread_mutex_t mutex;
  int spins;
} fastmutex_t;

// spin with a random back-off, then block (my_pthread_fastmutex_lock of
// MySQL 5.1 before 28f29b731383: glibc's random() takes a global lock)
int fastmutex_lock(fastmutex_t *mp)
{
  int res;
  int i;
  long maxdelay = 4;
  for(i = 0; i < mp->spins; i++)
  {
    res = pthread_mutex_trylock(&mp->mutex);
    if(res == 0)
      return 0;
    if(res != 16)
      return res;
    maxdelay += random() % 4 + 1;
  }
  return pthread_mutex_lock(&mp->mutex);
}

fastmutex_t stats_mutex;
long stats;

void count(void)
{
  fastmutex_lock(&stats_mutex);
  ++stats;
  pthread_mutex_unlock(&stats_mutex.mutex);
}

static void *worker(void *arg)
{
  append_log(2, (const char *)arg, 4);
  return 0;
}

int main(int argc, char **argv)
{
  pthread_t t;
  struct account a, b;
  threaded = argc > 1;
  pthread_create(&t, 0, worker, argv[0]);
  grep_output(argv[0], 4);
  registry_wait();
  static_alloc(16);
  transfer(&a, &b, 1);
  checked_append(1, argv[0], 4);
  count();
  return take();
}

// a lock pointer assigned twice: the key at the lock call is the value
// assigned right before it (Tcl's Tcl_MutexLock)
typedef struct tcl_mutex *Tcl_Mutex;
void *tcl_alloc(size_t);

void Tcl_MutexLock(Tcl_Mutex *mutexPtr)
{
  pthread_mutex_t *pmutexPtr;
  if(*mutexPtr == 0)
  {
    pmutexPtr = tcl_alloc(sizeof(pthread_mutex_t));
    *mutexPtr = (Tcl_Mutex)pmutexPtr;
  }
  pmutexPtr = *((pthread_mutex_t **)mutexPtr);
  pthread_mutex_lock(pmutexPtr);
}

void Tcl_MutexUnlock(Tcl_Mutex *mutexPtr)
{
  pthread_mutex_unlock(*((pthread_mutex_t **)mutexPtr));
}

Tcl_Mutex encoding_mutex;

void encoding_names(int fd)
{
  Tcl_MutexLock(&encoding_mutex);
  write(fd, "names", 5);
  Tcl_MutexUnlock(&encoding_mutex);
}

// lock and unlock macros that test the same condition (Berkeley DB's
// MUTEX_LOCK and MUTEX_UNLOCK): the unlock is not skipped in the region
struct environment
{
  pthread_mutex_t *mutex;
};

#define ENV_LOCK(env)                                                          \
  do                                                                           \
  {                                                                            \
    if((env)->mutex != 0 && pthread_mutex_lock((env)->mutex) != 0)             \
      return -1;                                                               \
  } while(0)

#define ENV_UNLOCK(env)                                                        \
  do                                                                           \
  {                                                                            \
    if((env)->mutex != 0 && pthread_mutex_unlock((env)->mutex) != 0)           \
      return -1;                                                               \
  } while(0)

int env_write(struct environment *env, int fd)
{
  ENV_LOCK(env);
  write(fd, "env", 3);
  ENV_UNLOCK(env);
  return 0;
}
