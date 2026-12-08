// A transient mapping in a library, as libxcrypt's yescrypt: crypt_rn()
// initialises a local region, the key derivation maps it (alloc_region,
// at least 512 bytes from a guard) and crypt_rn() unmaps it before it
// returns (free_region), so every call maps and unmaps. A mapping that the
// library keeps across calls (table_grow) is not transient and ranks lower.

#include <stddef.h>

void *mmap(void *, size_t, int, int, int, long);
int munmap(void *, size_t);

typedef struct
{
  void *base;
  size_t size;
} region_t;

static void *alloc_region(region_t *r, size_t size)
{
  void *base = mmap(0, size, 3, 0x22, -1, 0);
  r->base = base;
  r->size = size;
  return base;
}

static int free_region(region_t *r)
{
  return munmap(r->base, r->size);
}

static int kdf_body(region_t *local, size_t need)
{
  if(need < 512)
    return -1;
  return alloc_region(local, need) != 0 ? 0 : -1;
}

static int yescrypt_r(region_t *local, size_t need)
{
  return kdf_body(local, need);
}

int crypt_rn(const char *phrase, size_t need)
{
  region_t local = {0, 0};
  int result = yescrypt_r(&local, need);
  free_region(&local);
  return result;
}

static region_t table;

static void *map_table(size_t size)
{
  table.base = mmap(0, size, 3, 0x22, -1, 0);
  table.size = size;
  return table.base;
}

int table_grow(size_t need)
{
  if(need < 512)
    return -1;
  return map_table(need) != 0 ? 0 : -1;
}

// unmapped only if a check fails: the mapping is kept on success
static region_t nic;

int nic_map(int fd, size_t need)
{
  if(need < 512)
    return -1;
  void *base = mmap(0, need, 3, 1, fd, 0);
  if(base == 0 || *(int *)base != 0x51ed1)
  {
    munmap(base, need);
    return -1;
  }
  nic.base = base;
  nic.size = need;
  return 0;
}
