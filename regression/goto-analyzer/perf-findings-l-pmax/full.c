#include <sys/resource.h>

#include <stdio.h>
#include <stdlib.h>

// P-max: allocations made when the slots are full are not sized for a
// maximum

struct slot
{
  long id;
  void *data;
  char name[48];
};

void use(void *p);

// --- growth and chunk sites (not reported) ---

// a table grown by 32 when full (mairix's grow_abbrevs, wily's newenv)
int maxabbrevs = 32;
int nabbrevs;
struct slot *abbrevs;

void grow_abbrevs(void)
{
  maxabbrevs += 32;
  abbrevs = realloc(abbrevs, maxabbrevs * sizeof(struct slot));
}

void add_abbrev(void)
{
  if(nabbrevs == maxabbrevs)
    grow_abbrevs();
  abbrevs[nabbrevs++].id = 0;
}

// a free list doubled when full, in a loop bounded by a maximum
// (minimap2's kmp_free_rmq in its chaining loop)
struct kmp
{
  unsigned long n;
  unsigned long max;
  struct slot **buf;
};
struct kmp rmq_pool;
int max_gap = 10000;

void kmp_free(struct kmp *mp, struct slot *p)
{
  if(mp->n == mp->max)
  {
    mp->max = mp->max ? mp->max << 1 : 16;
    mp->buf = realloc(mp->buf, sizeof(struct slot *) * mp->max);
  }
  mp->buf[mp->n++] = p;
}

void chain(void)
{
  for(int i = 0; i < max_gap; ++i)
    kmp_free(&rmq_pool, NULL);
}

// a bank of cells allocated when the current one is full (ncbi-tools6's
// s_CompressedListGetNewCell), in a loop bounded by a maximum
#define CELLS_IN_BANK 4096
struct lookup
{
  int curr_cell;
  int curr_bank;
  struct slot *banks[64];
};
struct lookup the_lookup;
int max_hits = 2000;

struct slot *get_new_cell(struct lookup *l)
{
  if(l->curr_cell == CELLS_IN_BANK)
  {
    l->banks[l->curr_bank + 1] = malloc(CELLS_IN_BANK * sizeof(struct slot));
    l->curr_bank++;
    l->curr_cell = 0;
  }
  return l->banks[l->curr_bank] + l->curr_cell++;
}

void add_hits(void)
{
  for(int i = 0; i < max_hits; ++i)
    get_new_cell(&the_lookup)->id = i;
}

// a memory block allocated when the current one is full (f2c's mem), in a
// loop bounded by a maximum
struct memblock
{
  struct memblock *next;
  char buf[32000];
};
struct memblock *curmemblock;
char *mem_next;
char *mem_last;
int maxhash = 802;

char *mem(int n)
{
  char *rv = mem_next;
  char *s = rv + n;
  if(s >= mem_last)
  {
    struct memblock *b = malloc(sizeof(struct memblock));
    curmemblock->next = b;
    curmemblock = b;
    rv = b->buf;
    mem_last = rv + sizeof(b->buf);
    s = rv + n;
  }
  mem_next = s;
  return rv;
}

void hash_names(void)
{
  for(int i = 0; i < maxhash; ++i)
    use(mem(16));
}

// a table grown by 20 when no slot is free (inn's PROCwatch)
int proc_table_size;
struct slot *proc_table;

void proc_setup(int size)
{
  proc_table_size = size;
  proc_table = calloc(proc_table_size, sizeof(struct slot));
}

void proc_watch(void)
{
  int i;
  for(i = 0; i < proc_table_size; ++i)
    if(proc_table[i].id == 0)
      break;
  if(i == proc_table_size)
  {
    proc_table =
      realloc(proc_table, sizeof(struct slot) * (proc_table_size + 20));
    proc_table_size += 20;
  }
}

// a pool's first block, extended by its get function (sprai's init_ElPool
// and getEl)
struct el_pool
{
  struct el_pool *ext;
  struct slot *elements;
  unsigned long count;
  unsigned long size;
};
int MaxFragSize = 131072;

void init_el_pool(struct el_pool *pool, unsigned long size)
{
  pool->ext = NULL;
  pool->count = 0;
  pool->size = size;
  pool->elements = malloc(sizeof(struct slot) * size);
}

struct slot *get_el(struct el_pool *pool)
{
  if(pool->count >= pool->size)
  {
    if(pool->ext == NULL)
    {
      pool->ext = malloc(sizeof(struct el_pool));
      init_el_pool(pool->ext, pool->size * 1.4);
    }
    return get_el(pool->ext);
  }
  return &pool->elements[pool->count++];
}

// --- preallocations (reported) ---

// a pool that is never extended (sprai's init_colPool)
struct col_pool
{
  struct slot *cols;
  unsigned long count;
  unsigned long size;
};

void init_col_pool(struct col_pool *pool, unsigned long size)
{
  pool->count = 0;
  pool->size = size;
  pool->cols = malloc(sizeof(struct slot) * size);
}

// a table preallocated for a maximum and grown past it (Montage's topen):
// the growth site is not counted with the preallocation
int mtbl_maxcol;
struct slot *tbl_rec;

void topen(const char *header)
{
  int ncol = 0;
  mtbl_maxcol = 4096;
  tbl_rec = malloc(mtbl_maxcol * sizeof(struct slot));
  for(int i = 0; header[i] != '\0'; ++i)
  {
    if(header[i] != '|')
      continue;
    ++ncol;
    if(ncol > mtbl_maxcol)
    {
      mtbl_maxcol += 4096;
      tbl_rec = realloc(tbl_rec, mtbl_maxcol * sizeof(struct slot));
    }
  }
}

int main(int argc, char **argv)
{
  struct rlimit rl;
  struct el_pool el_pool;
  struct col_pool col_pool;
  getrlimit(RLIMIT_NOFILE, &rl);
  proc_setup(rl.rlim_cur);
  proc_watch();
  add_abbrev();
  char line[256];
  while(fgets(line, sizeof(line), stdin) != NULL)
  {
    chain();
    add_hits();
    hash_names();
  }
  init_el_pool(&el_pool, MaxFragSize);
  get_el(&el_pool);
  init_col_pool(&col_pool, MaxFragSize);
  topen(argc > 1 ? argv[1] : "");
  return 0;
}
