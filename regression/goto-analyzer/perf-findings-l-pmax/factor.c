#include <stdlib.h>

// P-max: the count of slots is the maximum times the constant factors on
// the way to the allocation

struct col
{
  int col_inf[6];
  int col_depth;
  double pre_calc[6];
  struct col *prev;
  struct col *next;
};

struct col_pool
{
  struct col *cols;
  unsigned long count;
  unsigned long size;
};

// sprai's myrealigner: the column pool has MaxFragSize * (1 + MaxIns) slots
int MaxFragSize = 131072;

void init_col_pool(struct col_pool *pool, unsigned long size)
{
  pool->count = 0;
  pool->size = size;
  pool->cols = malloc(sizeof(struct col) * size);
}

// a factor in the count itself
int max_clients = 1024;
struct col *client_cols;

int main(void)
{
  struct col_pool pool;
  unsigned long long MaxIns = 31;
  unsigned long colsize = (unsigned long long)(MaxFragSize * (1 + MaxIns));
  init_col_pool(&pool, colsize);
  client_cols = calloc(max_clients * 4, sizeof(struct col));
  return 0;
}
