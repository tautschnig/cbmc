// Linux kernel shapes: a buffer lock handed to the I/O that releases it
// (ext4's __ext4_get_inode_loc and ext4_read_bh_nowait), spin_lock_irqsave
// through spinlock_check, sleeping under a spin lock, the .sched section
// and __init code.

struct buffer_head
{
  unsigned long b_state;
};
typedef struct spinlock
{
  int rlock;
} spinlock_t;
struct mutex
{
  int owner;
};

void lock_buffer(struct buffer_head *bh);
void unlock_buffer(struct buffer_head *bh);
void bh_submit(struct buffer_head *bh, unsigned int opf, void (*end)(void *));
void wait_on_buffer(struct buffer_head *bh);
void bh_end_read(void *bio);
int buffer_uptodate(struct buffer_head *bh);
void spin_lock(spinlock_t *lock);
void spin_unlock(spinlock_t *lock);
unsigned long _raw_spin_lock_irqsave(int *lock);
void spin_unlock_irqrestore(spinlock_t *lock, unsigned long flags);
void mutex_lock(struct mutex *lock);
void mutex_unlock(struct mutex *lock);
void *memset(void *, int, unsigned long);

static inline int *spinlock_check(spinlock_t *lock)
{
  return &lock->rlock;
}

// ext4_read_bh_nowait: unlocks an up-to-date buffer, else submits the read,
// whose completion unlocks it: a hand-off, not a release
void read_bh_nowait(struct buffer_head *bh)
{
  if(buffer_uptodate(bh))
  {
    unlock_buffer(bh);
    return;
  }
  bh_submit(bh, 0, bh_end_read);
}

// ext4_read_bh: the same, then waits: a release
int read_bh(struct buffer_head *bh)
{
  if(buffer_uptodate(bh))
  {
    unlock_buffer(bh);
    return 0;
  }
  bh_submit(bh, 0, bh_end_read);
  wait_on_buffer(bh);
  return buffer_uptodate(bh) ? 0 : -5;
}

// __ext4_get_inode_loc: the buffer lock is held across the disk read
int get_inode_loc(struct buffer_head *bh, char *data, unsigned long size)
{
  lock_buffer(bh);
  if(buffer_uptodate(bh))
  {
    unlock_buffer(bh);
    return 0;
  }
  if(size == 0)
  {
    memset(data, 0, size);
    unlock_buffer(bh);
    return 0;
  }
  read_bh_nowait(bh);
  wait_on_buffer(bh);
  return buffer_uptodate(bh) ? 0 : -5;
}

// readahead: the completion releases the lock; the function is no lock
// wrapper and the region does not escape
void read_ahead(struct buffer_head *bh)
{
  lock_buffer(bh);
  read_bh_nowait(bh);
}

int read_sync(struct buffer_head *bh)
{
  lock_buffer(bh);
  return read_bh(bh);
}

spinlock_t table_lock;
struct mutex config_mutex;
int table_size;

// a sleeping lock under a spin lock: a correctness bug, reported separately
void resize_table(void)
{
  spin_lock(&table_lock);
  mutex_lock(&config_mutex);
  table_size++;
  mutex_unlock(&config_mutex);
  spin_unlock(&table_lock);
}

struct queue
{
  spinlock_t lock;
  int n;
};

// spin_lock_irqsave(&q->lock, flags) pairs with spin_unlock_irqrestore
void wake(struct queue *q)
{
  unsigned long flags = _raw_spin_lock_irqsave(spinlock_check(&q->lock));
  q->n++;
  spin_unlock_irqrestore(&q->lock, flags);
}

// a function of the .sched section sleeps
__attribute__((section(".sched.text"))) void wait_for_it(void)
{
}

void slow_path(void)
{
  spin_lock(&table_lock);
  wait_for_it();
  spin_unlock(&table_lock);
}

// __init code runs once: no finding
__attribute__((section(".init.text"))) int start_kernel(void)
{
  mutex_lock(&config_mutex);
  memset(&table_size, 0, (unsigned long)table_size);
  mutex_unlock(&config_mutex);
  return 0;
}

// scope-based locking, guard(spinlock)(&table_lock): the constructor takes
// the lock and the destructor named by the cleanup attribute releases it
// when the guard goes out of scope
typedef struct
{
  spinlock_t *lock;
} class_spinlock_t;

static inline class_spinlock_t class_spinlock_constructor(spinlock_t *l)
{
  class_spinlock_t _t = {.lock = l}, *_T = &_t;
  spin_lock(_T->lock);
  return _t;
}

static inline void class_spinlock_destructor(class_spinlock_t *_T)
{
  spin_unlock(_T->lock);
}

int guarded_size(void)
{
  class_spinlock_t scope __attribute__((cleanup(class_spinlock_destructor))) =
    class_spinlock_constructor(&table_lock);
  return table_size;
}

// a callee that drops the caller's global lock while it sleeps (as
// __wait_on_freeing_inode with inode_hash_lock): its sleep is not under
// the lock
void schedule(void);

static void wait_for_freeing(void)
{
  spin_unlock(&table_lock);
  schedule();
  spin_lock(&table_lock);
}

int find_entry(void)
{
  spin_lock(&table_lock);
  if(table_size < 0)
    wait_for_freeing();
  int n = table_size;
  spin_unlock(&table_lock);
  return n;
}

// wait_event_lock_irq(): unlock, sleep and lock again in a loop
static void wait_until_positive(void)
{
  while(table_size <= 0)
  {
    spin_unlock(&table_lock);
    schedule();
    spin_lock(&table_lock);
  }
}

int take_entry(void)
{
  spin_lock(&table_lock);
  wait_until_positive();
  int n = --table_size;
  spin_unlock(&table_lock);
  return n;
}

// the same with a lock in an object passed to the callee
static void wait_on_queue(struct queue *queue)
{
  spin_unlock(&queue->lock);
  schedule();
  spin_lock(&queue->lock);
}

int queue_take(struct queue *q)
{
  spin_lock(&q->lock);
  if(q->n == 0)
    wait_on_queue(q);
  int n = --q->n;
  spin_unlock(&q->lock);
  return n;
}

// xennet_open: the lock pointer is assigned at the top of the loop and
// read after a branch at the unlock; the region ends there, so the mutex
// at the top of the next iteration is not under the spin lock
void open_queues(struct queue *queues, int n)
{
  struct queue *queue = 0;
  for(int i = 0; i < n; ++i)
  {
    queue = &queues[i];
    mutex_lock(&config_mutex);
    mutex_unlock(&config_mutex);
    spin_lock(&queue->lock);
    if(queue->n > 0)
      queue->n = 0;
    spin_unlock(&queue->lock);
  }
}
