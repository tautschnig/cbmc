// Mappings made once per object or after a change: git's load_pack_mtimes()
// returns if the pack already holds its mapping, ALSA's shm plugin maps a
// new ring-buffer pointer only if the server flagged it as changed, and
// dconf re-opens (and re-maps) its shared memory only if the database was
// flagged as invalidated (through a function pointer named needs_reopen).
// They rank down; a mapping per request without such a test does not.

#include <stddef.h>

void *mmap(void *, size_t, int, int, int, long);

struct pack
{
  void *mtimes_map;
  size_t mtimes_size;
};

static int load_pack_mtimes(struct pack *p, int fd)
{
  if(p->mtimes_map)
    return 0;
  if(p->mtimes_size < 12)
    return -1;
  p->mtimes_map = mmap(0, p->mtimes_size, 1, 1, fd, 0);
  return 0;
}

int want_cruft_object_mtime(struct pack **packs, int n, int fd)
{
  for(int i = 0; i < n; ++i)
    load_pack_mtimes(packs[i], fd);
  return 0;
}

struct hw_control
{
  int changed;
  int fd;
};

struct ctrl
{
  struct hw_control hw;
  void *rbptr;
};

static void new_rbptr(struct ctrl *c, size_t size)
{
  if(size < 64)
    return;
  c->rbptr = mmap(0, size, 1, 1, c->hw.fd, 0);
}

int shm_action(struct ctrl *c, size_t size)
{
  if(c->hw.changed)
  {
    new_rbptr(c, size);
    c->hw.changed = 0;
  }
  return 0;
}

struct source;
struct source_vtable
{
  int (*needs_reopen)(struct source *);
  void *(*reopen)(struct source *);
};

struct source
{
  const struct source_vtable *vtable;
  void *values;
  int fd;
};

static int user_needs_reopen(struct source *s)
{
  return s->fd < 0;
}

static void *shm_open_map(struct source *s, size_t size)
{
  if(size > 16)
    return 0;
  return mmap(0, size, 1, 1, s->fd, 0);
}

static void *user_reopen(struct source *s)
{
  return shm_open_map(s, 1);
}

const struct source_vtable user_vtable = {user_needs_reopen, user_reopen};

int source_refresh(struct source *source)
{
  if(source->vtable->needs_reopen(source))
  {
    source->values = source->vtable->reopen(source);
    return 1;
  }
  return 0;
}

int acquire_sources(struct source **sources, int n)
{
  int changed = 0;
  for(int i = 0; i < n; ++i)
    changed |= source_refresh(sources[i]);
  return changed;
}

// per request, without a test
void *map_request(int fd, size_t size)
{
  if(size < 1)
    return 0;
  return mmap(0, size, 1, 1, fd, 0);
}
