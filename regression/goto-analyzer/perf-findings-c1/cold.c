// Error paths under a lock are not work: calls of functions that report
// errors or do not return are not followed, and their callees not counted;
// nor is one-time initialisation (pthread_once), and the do-while(0) of a
// macro is no loop.

typedef __typeof__(sizeof(int)) size_t;
typedef struct
{
  int opaque;
} pthread_mutex_t;

int pthread_mutex_lock(pthread_mutex_t *);
int pthread_mutex_unlock(pthread_mutex_t *);
long write(int, const void *, size_t);
void abort(void);
int pthread_once(int *, void (*)(void));
__attribute__((noreturn)) void fatal(const char *);

pthread_mutex_t lock;
int table[16];
int once;

static void init_table(void)
{
  write(1, "init", 4);
}

#define CHECK(condition)                                                       \
  do                                                                           \
  {                                                                            \
    if(!(condition))                                                           \
      fatal("check");                                                          \
  } while(0)

static void report(const char *message)
{
  write(2, message, 8);
  abort();
}

__attribute__((noreturn)) void fatal(const char *message)
{
  report(message);
  abort();
}

int lookup(int key)
{
  pthread_mutex_lock(&lock);
  pthread_once(&once, init_table);
  if(key < 0)
    fatal("bad key");
  CHECK(key < 16);
  int value = table[key];
  pthread_mutex_unlock(&lock);
  return value;
}

int main(int argc, char **argv)
{
  return lookup(argc);
}
