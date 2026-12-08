// Once-guards with an early return, also of a static local variable:
// rdma-core's rs_configure() (librdmacm/rsocket.c) checks a function-local
// `static int init` before it locks, checks it again under the lock and
// sets it after reading its configuration files. The check before the lock
// is a return, not a jump over the acquisition.

typedef struct
{
  int opaque;
} pthread_mutex_t;
typedef struct file FILE;

int pthread_mutex_lock(pthread_mutex_t *);
int pthread_mutex_unlock(pthread_mutex_t *);
FILE *fopen(const char *, const char *);
int fscanf(FILE *, const char *, ...);
int fclose(FILE *);

static pthread_mutex_t mut;
static int def_mem;

void rs_configure(void)
{
  FILE *f;
  static int init;

  if(init)
    return;

  pthread_mutex_lock(&mut);
  if(init)
    goto out;

  f = fopen("/etc/rdma/rsocket/mem_default", "r");
  if(f != 0)
  {
    fscanf(f, "%d", &def_mem);
    fclose(f);
  }
  init = 1;
out:
  pthread_mutex_unlock(&mut);
}

// the same work without the guard: per call
void rs_reconfigure(void)
{
  FILE *f;
  pthread_mutex_lock(&mut);
  f = fopen("/etc/rdma/rsocket/mem_default", "r");
  if(f != 0)
  {
    fscanf(f, "%d", &def_mem);
    fclose(f);
  }
  pthread_mutex_unlock(&mut);
}
