// A block that ends in a call of a user function declared noreturn (git's
// die(), declared with NORETURN) is cold as a whole, as one that ends in
// abort(): the log call before it is part of the error path, not work under
// the lock. goto-cc records the flag of both spellings on the return type.

typedef __typeof__(sizeof(int)) size_t;
typedef struct
{
  int opaque;
} pthread_mutex_t;

int pthread_mutex_lock(pthread_mutex_t *);
int pthread_mutex_unlock(pthread_mutex_t *);
long write(int, const void *, size_t);
long send(int, const void *, size_t, int);
__attribute__((noreturn)) void die(const char *message);
_Noreturn void fatal(int code);
void warn(const char *message);

static int log_socket;

static void log_meta(const char *file, int line, const char *text)
{
  write(2, text, 8);
  send(log_socket, file, (size_t)line, 0);
}

struct item
{
  struct item *next;
  struct item *prev;
};

static struct item *items;
static pthread_mutex_t items_lock;

// the check ends in die(): cold
void remove_die(struct item *i)
{
  pthread_mutex_lock(&items_lock);
  if(items == 0)
  {
    log_meta(__FILE__, __LINE__, "empty");
    die("empty list");
  }
  if(i->prev != 0)
    i->prev->next = i->next;
  pthread_mutex_unlock(&items_lock);
}

// the check ends in fatal(): cold
void remove_fatal(struct item *i)
{
  pthread_mutex_lock(&items_lock);
  if(items == 0)
  {
    log_meta(__FILE__, __LINE__, "empty");
    fatal(1);
  }
  if(i->prev != 0)
    i->prev->next = i->next;
  pthread_mutex_unlock(&items_lock);
}

// warn() returns: the log call is work under the lock
void remove_warn(struct item *i)
{
  pthread_mutex_lock(&items_lock);
  if(items == 0)
  {
    log_meta(__FILE__, __LINE__, "empty");
    warn("empty list");
  }
  if(i->prev != 0)
    i->prev->next = i->next;
  pthread_mutex_unlock(&items_lock);
}
