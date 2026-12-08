// The block of a failed assertion is cold as a whole: PulseAudio's
// pa_assert() logs (a call that writes and sends) and then calls abort(),
// so the log call is part of the error path, not work under the lock. The
// same log call on a path that continues is work.

typedef __typeof__(sizeof(int)) size_t;
typedef struct
{
  int opaque;
} pthread_mutex_t;

int pthread_mutex_lock(pthread_mutex_t *);
int pthread_mutex_unlock(pthread_mutex_t *);
long write(int, const void *, size_t);
long send(int, const void *, size_t, int);
void abort(void);

static int log_socket;

static void log_meta(const char *file, int line, const char *text)
{
  write(2, text, 8);
  send(log_socket, file, (size_t)line, 0);
}

#define my_assert(condition)                                                   \
  do                                                                           \
  {                                                                            \
    if(!(condition))                                                           \
    {                                                                          \
      log_meta(__FILE__, __LINE__, #condition);                                \
      abort();                                                                 \
    }                                                                          \
  } while(0)

struct item
{
  struct item *next;
  struct item *prev;
};

static struct item *items;
static pthread_mutex_t items_lock;

// the list removal of PA_LLIST_REMOVE with its assertion
void remove_item(struct item *i)
{
  pthread_mutex_lock(&items_lock);
  my_assert(items != 0);
  if(i->prev != 0)
    i->prev->next = i->next;
  else
    items = i->next;
  pthread_mutex_unlock(&items_lock);
}

// the log call on a path that goes on: work under the lock
void remove_logged(struct item *i)
{
  pthread_mutex_lock(&items_lock);
  if(items == 0)
    log_meta(__FILE__, __LINE__, "empty");
  if(i->prev != 0)
    i->prev->next = i->next;
  pthread_mutex_unlock(&items_lock);
}
