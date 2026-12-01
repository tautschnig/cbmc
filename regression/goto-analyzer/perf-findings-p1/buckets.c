// A library of buckets, as APR's: a file bucket is mapped when it is read,
// if it is at least MAP_THRESHOLD bytes; buckets larger than MAP_LIMIT are
// mapped in pieces; otherwise the file is read into a heap buffer.
#include <stddef.h>
#include <stdlib.h>
#include <unistd.h>

#define MAP_THRESHOLD 1
#define MAP_LIMIT (4 * 1024 * 1024)

typedef struct pool pool_t;
typedef struct
{
  void *base;
  size_t size;
} mapping_t;

#ifdef ONE_MODEL
#  include "mmap_lib.c"
#else
int mapping_create(mapping_t *m, int fd, long offset, size_t size, pool_t *p);
#endif

typedef struct bucket bucket_t;
typedef struct
{
  const char *name;
  int (*read)(bucket_t *b, const char **data, size_t *length);
  void (*destroy)(void *data);
} bucket_type_t;

struct bucket
{
  const bucket_type_t *type;
  size_t length;
  long start;
  void *data;
  bucket_t *next;
};

typedef struct
{
  int fd;
  int can_map;
  pool_t *pool;
  mapping_t map;
} file_data_t;

void thread_pool_start(void *(*run)(void *));

static int file_make_map(bucket_t *e, size_t length, long offset, pool_t *p)
{
  file_data_t *a = e->data;
  if(!a->can_map)
    return 0;
  if(length > MAP_LIMIT)
  {
    if(mapping_create(&a->map, a->fd, offset, MAP_LIMIT, p) != 0)
      return 0;
    length = MAP_LIMIT;
  }
  else if(
    length < MAP_THRESHOLD ||
    mapping_create(&a->map, a->fd, offset, length, p) != 0)
  {
    return 0;
  }
  e->length = length;
  return 1;
}

static int file_bucket_read(bucket_t *e, const char **data, size_t *length)
{
  file_data_t *a = e->data;
  size_t filelength = e->length;
  if(file_make_map(e, filelength, e->start, a->pool))
  {
    *data = a->map.base;
    *length = e->length;
    return 0;
  }
  char *buf = malloc(filelength);
  pread(a->fd, buf, filelength, e->start);
  *data = buf;
  *length = filelength;
  return 0;
}

static void file_bucket_destroy(void *data)
{
  free(data);
}

const bucket_type_t bucket_type_file = {
  "FILE",
  file_bucket_read,
  file_bucket_destroy};

// the client's loop over the buckets of a brigade
size_t brigade_flatten(bucket_t *first, char *out, size_t size)
{
  size_t done = 0;
  for(bucket_t *e = first; e != NULL && done < size; e = e->next)
  {
    const char *data;
    size_t length;
    if(e->type->read(e, &data, &length) != 0)
      return done;
    for(size_t i = 0; i < length && done < size; ++i)
      out[done++] = data[i];
  }
  return done;
}

static void *pool_worker(void *arg)
{
  return arg;
}

void thread_pool_create(void)
{
  thread_pool_start(pool_worker);
}
