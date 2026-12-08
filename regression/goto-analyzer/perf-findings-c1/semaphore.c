// Semaphores that count events are no locks: audit's auplugin signals
// "queue has data" with a semaphore initialised to 0 (sem_wait in
// dequeue(), sem_post by the producer), and Boehm GC's
// GC_suspend_ack_sem counts acknowledgements that signal handlers post.
// A semaphore initialised to 1 and posted after the work is a lock.

typedef __typeof__(sizeof(int)) size_t;
typedef struct
{
  int opaque;
} sem_t;

int sem_init(sem_t *, int, unsigned);
int sem_wait(sem_t *);
int sem_post(sem_t *);
long write(int, const void *, size_t);

static sem_t queue_nonempty;
static int queue[64];
static int head, tail;

void queue_init(void)
{
  sem_init(&queue_nonempty, 0, 0);
}

void enqueue(int event)
{
  queue[tail++ % 64] = event;
  sem_post(&queue_nonempty);
}

// returns with the semaphore "held": a lock wrapper for the census
static int dequeue(void)
{
  sem_wait(&queue_nonempty);
  return queue[head++ % 64];
}

void outbound_thread_feed(void)
{
  for(;;)
  {
    int e = dequeue();
    write(1, &e, sizeof(e));
  }
}

// posted by other threads' signal handlers, never in this function
static sem_t ack_sem;
static int threads;

void stop_world(void)
{
  for(int i = 0; i < threads; ++i)
    write(2, "stop", 4);
  for(int i = 0; i < threads; ++i)
    sem_wait(&ack_sem);
  write(2, "stopped", 7);
}

void suspend_handler(int signal)
{
  sem_post(&ack_sem);
}

// a binary semaphore used as a lock
static sem_t log_sem;

void log_init(void)
{
  sem_init(&log_sem, 0, 1);
}

void log_line(const char *text, size_t n)
{
  sem_wait(&log_sem);
  write(2, text, n);
  sem_post(&log_sem);
}
