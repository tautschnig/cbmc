// A library that wraps mmap, as APR's apr_mmap_create: the mapping is
// released by a cleanup that the wrapper registers with the pool.
#include <sys/mman.h>

#include <stddef.h>

typedef struct pool pool_t;
typedef struct
{
  void *base;
  size_t size;
} mapping_t;

void pool_cleanup_register(pool_t *p, void *data, int (*cleanup)(void *));

static int mapping_cleanup(void *data)
{
  mapping_t *m = data;
  return munmap(m->base, m->size);
}

int mapping_create(mapping_t *m, int fd, long offset, size_t size, pool_t *p)
{
  m->base = mmap(NULL, size, PROT_READ, MAP_SHARED, fd, offset);
  if(m->base == MAP_FAILED)
    return 1;
  m->size = size;
  pool_cleanup_register(p, m, mapping_cleanup);
  return 0;
}
