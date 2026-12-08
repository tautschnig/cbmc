// Mappings that an allocator's segment cache makes or advises to manage
// memory: Erlang's mseg drops cached segments in a loop and its
// os_unreserve_physical() remaps the range, Boehm GC returns free blocks
// to the system with madvise in GC_unmap_gap(). They exist to avoid
// mappings per call and rank down; a mapping per request does not.

#include <stddef.h>

void *mmap(void *, size_t, int, int, int, long);
int madvise(void *, size_t, int);

static void *os_unreserve_physical(void *p, size_t size)
{
  if(size > 65536)
    return 0;
  return mmap(p, size, 0, 0x32, -1, 0);
}

static void erts_munmap(void *p, size_t size)
{
  os_unreserve_physical(p, size);
}

static void mseg_destroy(void *seg, size_t size)
{
  erts_munmap(seg, size);
}

void mseg_drop_cache_size(void **segs, size_t *sizes, int n)
{
  for(int i = 0; i < n; ++i)
    mseg_destroy(segs[i], sizes[i]);
}

static void block_unmap_inner(void *start, size_t len)
{
  if(len > 4096)
    return;
  madvise(start, len, 4);
}

static void GC_unmap_gap(void *start, size_t len)
{
  block_unmap_inner(start, len);
}

void GC_merge_unmapped(void **blocks, size_t *lens, int n)
{
  for(int i = 0; i < n; ++i)
    GC_unmap_gap(blocks[i], lens[i]);
}

void *map_request(int fd, size_t size)
{
  if(size < 1)
    return 0;
  return mmap(0, size, 1, 1, fd, 0);
}
