// Lock pairing shapes from server workloads (critical-section census,
// round 3): PostgreSQL's buffer content locks and nginx's thread pool.
#include <pthread.h>
#include <stddef.h>
#include <unistd.h>

// PostgreSQL 18: LockBuffer(buffer, mode) releases the buffer's content
// lock if mode is BUFFER_LOCK_UNLOCK and acquires it otherwise; the lock is
// reached through two accessor functions.
typedef struct LWLock
{
  int state;
} LWLock;
extern void LWLockAcquire(LWLock *lock, int mode);
extern void LWLockRelease(LWLock *lock);

typedef struct BufferDesc
{
  int tag;
  LWLock content_lock;
} BufferDesc;
typedef union BufferDescPadded
{
  BufferDesc bufferdesc;
  char pad[64];
} BufferDescPadded;
BufferDescPadded *BufferDescriptors;
typedef int Buffer;

#define BUFFER_LOCK_UNLOCK 0
#define BUFFER_LOCK_SHARE 1
#define BUFFER_LOCK_EXCLUSIVE 2

static inline BufferDesc *GetBufferDescriptor(unsigned id)
{
  return &(BufferDescriptors[id]).bufferdesc;
}

static inline LWLock *BufferDescriptorGetContentLock(const BufferDesc *bdesc)
{
  return (LWLock *)(&bdesc->content_lock);
}

extern void elog_error(int mode);

void LockBuffer(Buffer buffer, int mode)
{
  BufferDesc *buf;
  if(buffer < 0)
    return;
  buf = GetBufferDescriptor(buffer - 1);
  if(mode == BUFFER_LOCK_UNLOCK)
    LWLockRelease(BufferDescriptorGetContentLock(buf));
  else if(mode == BUFFER_LOCK_SHARE)
    LWLockAcquire(BufferDescriptorGetContentLock(buf), 1);
  else if(mode == BUFFER_LOCK_EXCLUSIVE)
    LWLockAcquire(BufferDescriptorGetContentLock(buf), 0);
  else
    elog_error(mode);
}

void UnlockReleaseBuffer(Buffer buffer)
{
  LockBuffer(buffer, BUFFER_LOCK_UNLOCK);
}

int ConditionalLockBuffer(Buffer buffer)
{
  BufferDesc *buf = GetBufferDescriptor(buffer - 1);
  extern int LWLockConditionalAcquire(LWLock * lock, int mode);
  return LWLockConditionalAcquire(BufferDescriptorGetContentLock(buf), 0);
}

int page_update(Buffer buffer, const char *data, size_t n)
{
  LockBuffer(buffer, BUFFER_LOCK_EXCLUSIVE);
  ssize_t written = write(3, data, n);
  LockBuffer(buffer, BUFFER_LOCK_UNLOCK);
  return written < 0;
}

int page_read(Buffer buffer, char *data, size_t n)
{
  LockBuffer(buffer, BUFFER_LOCK_SHARE);
  ssize_t got = read(3, data, n);
  UnlockReleaseBuffer(buffer);
  return got < 0;
}

int page_try(Buffer buffer)
{
  if(!ConditionalLockBuffer(buffer))
    return 0;
  sleep(1);
  LockBuffer(buffer, BUFFER_LOCK_UNLOCK);
  return 1;
}

// a mode that is not a constant: neither an acquisition nor a release
void page_mode(Buffer buffer, int mode)
{
  LockBuffer(buffer, mode);
}

// nginx: ngx_thread_cond_wait(cond, mtx, log) waits on the caller's mutex;
// its error path logs
typedef struct
{
  pthread_mutex_t mtx;
  pthread_cond_t cond;
  void *first;
} queue_t;
queue_t queue;

// (nginx's logger, on error paths)
void ngx_log_error_core(int level, const char *text)
{
  char buffer[64];
  write(2, buffer, sizeof buffer);
  (void)level;
  (void)text;
}

int thread_cond_wait(pthread_cond_t *cond, pthread_mutex_t *mtx, int log)
{
  int err = pthread_cond_wait(cond, mtx);
  if(err == 0)
    return 0;
  ngx_log_error_core(log, "pthread_cond_wait() failed");
  return -1;
}

// nginx's ngx_thread_task_post: an error of pthread_cond_signal is logged
void pool_post(void *task)
{
  pthread_mutex_lock(&queue.mtx);
  queue.first = task;
  if(pthread_cond_signal(&queue.cond) != 0)
    ngx_log_error_core(2, "pthread_cond_signal() failed");
  pthread_mutex_unlock(&queue.mtx);
}

void *pool_cycle(void *arg)
{
  for(;;)
  {
    pthread_mutex_lock(&queue.mtx);
    while(queue.first == NULL)
    {
      if(thread_cond_wait(&queue.cond, &queue.mtx, 2) != 0)
      {
        pthread_mutex_unlock(&queue.mtx);
        return NULL;
      }
    }
    void *task = queue.first;
    queue.first = NULL;
    pthread_mutex_unlock(&queue.mtx);
    if(task == arg)
      break;
  }
  return NULL;
}

int main(void)
{
  char data[16];
  page_update(1, data, sizeof data);
  page_read(1, data, sizeof data);
  page_try(1);
  page_mode(1, 2);
  pthread_t t;
  pthread_create(&t, NULL, pool_cycle, NULL);
  pool_post(data);
  return 0;
}
