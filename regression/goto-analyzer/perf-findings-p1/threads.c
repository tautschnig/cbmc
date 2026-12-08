// A library that starts no threads: its mappings per call contend on the
// kernel's address space lock only in clients that run them on several
// threads. libxcrypt's crypt_r() is called by slapd's worker threads
// (OpenLDAP starts threads); flashrom's physical-memory mapping is only
// called by the single-threaded flashrom tool. threaded-clients.tsv lists
// the client packages that start threads and call each function.

#include <stddef.h>

void *mmap(void *, size_t, int, int, int, long);
int munmap(void *, size_t);

static void *alloc_region(size_t size)
{
  if(size < 512)
    return 0;
  return mmap(0, size, 3, 0x22, -1, 0);
}

int crypt_r(const char *phrase, size_t size)
{
  void *region = alloc_region(size);
  int result = region != 0 && phrase != 0;
  munmap(region, size);
  return result;
}

static void *physmap_common(int fd, size_t size)
{
  if(size > 4096)
    return 0;
  return mmap(0, size, 1, 1, fd, 0);
}

void *physmap_ro(int fd, size_t size)
{
  return physmap_common(fd, size);
}
