#include <stddef.h>

// ProFTPD's pools (src/pool.c, Apache 1.3's alloc.c): palloc(pool *,
// size_t) rounds requests up to 8 bytes inside the pool's blocks, so no
// size class is crossed (not PostgreSQL's AllocSet palloc(Size))
typedef struct pool_rec pool;
void *palloc(pool *p, size_t size);
void *pcalloc(pool *p, size_t size);

// 72 bytes: just over 64, an AllocSet class, but not a pool's
struct sched_obj
{
  struct sched_obj *next;
  struct sched_obj *prev;
  pool *pool;
  void *cb;
  void *arg;
  long when;
  long loops;
  long interval;
  int flags;
  int id;
};

// 72 -> 64 bytes by a reorder: the pool saves the 8 bytes, no more
struct timer
{
  struct timer *next;
  struct timer *prev;
  long count;
  long interval;
  int timerno;
  void *mod;
  void *callback;
  const char *desc;
  char remove;
};

// PostgreSQL's logical decoding changes (reorderbuffer.c) in a Generation
// context: MAXALIGN(n) plus an 8-byte header, no power-of-two classes
typedef struct MemoryContextData *MemoryContext;
MemoryContext GenerationContextCreate(
  MemoryContext parent,
  const char *name,
  size_t min_context_size,
  size_t init_block_size,
  size_t max_block_size);
void *MemoryContextAlloc(MemoryContext context, size_t size);
struct change
{
  int action;
  void *txn;
  long lsn;
  char clear_toast_afterwards;
  void *data;
};
struct reorder_buffer
{
  MemoryContext change_context;
  struct change *last;
};

pool *permanent_pool;
struct sched_obj *scheds;
struct timer *timers;
struct reorder_buffer *rb;

void decode(int n)
{
  for(int i = 0; i < n; ++i)
  {
    struct change *c =
      MemoryContextAlloc(rb->change_context, sizeof(struct change));
    rb->last = c;
  }
}

int main(int argc, char **argv)
{
  MemoryContext context = GenerationContextCreate(0, "Change", 0, 0, 0);
  rb->change_context = context;
  for(int i = 0; i < argc; ++i)
  {
    struct sched_obj *s = palloc(permanent_pool, sizeof(struct sched_obj));
    s->next = scheds;
    scheds = s;
    struct timer *t = pcalloc(permanent_pool, sizeof(struct timer));
    t->next = timers;
    timers = t;
  }
  decode(argc);
  return 0;
}
