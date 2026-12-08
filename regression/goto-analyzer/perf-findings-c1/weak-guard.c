// Locks behind tests of weak symbols: libselinux declares the POSIX thread
// functions weak and calls them only if they exist (selinux_internal.h's
// __pthread_mutex_lock and __pthread_mutex_unlock, used by the selinux_log
// macro). The lock and the unlock are guarded by different tests; the
// region must still end at the unlock.

#define NULL ((void *)0)

typedef struct
{
  int opaque;
} pthread_mutex_t;

int pthread_mutex_lock(pthread_mutex_t *);
int pthread_mutex_unlock(pthread_mutex_t *);
int open(const char *, int);
int close(int);

#pragma weak pthread_mutex_lock
#pragma weak pthread_mutex_unlock

#define __pthread_mutex_lock(LOCK)                                             \
  do                                                                           \
  {                                                                            \
    if(pthread_mutex_lock != NULL)                                             \
      pthread_mutex_lock(LOCK);                                                \
  } while(0)

#define __pthread_mutex_unlock(LOCK)                                           \
  do                                                                           \
  {                                                                            \
    if(pthread_mutex_unlock != NULL)                                           \
      pthread_mutex_unlock(LOCK);                                              \
  } while(0)

static pthread_mutex_t log_mutex;
void (*log_callback)(const char *);

#define selinux_log(text)                                                      \
  do                                                                           \
  {                                                                            \
    __pthread_mutex_lock(&log_mutex);                                          \
    log_callback(text);                                                        \
    __pthread_mutex_unlock(&log_mutex);                                        \
  } while(0)

int restorecon(const char *path)
{
  selinux_log("restorecon");
  int fd = open(path, 0);
  if(fd < 0)
    return -1;
  close(fd);
  return 0;
}
