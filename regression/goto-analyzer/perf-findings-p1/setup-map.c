// Mappings on set-up paths: open-iscsi's iscsiuio maps a NIC's control
// region when it opens the NIC (qedi_open, through the NIC's operations in
// its event loop), libX11 maps its compose cache when an input method is
// opened (_XimLocalOpenIM), PipeWire maps a client's .flatpak-info when the
// client registers (finish_register). They rank down. APR's
// apr_mmap_create maps a file bucket per request: a name that describes
// the mapping is not a set-up name.

#include <stddef.h>

void *mmap(void *, size_t, int, int, int, long);

struct nic;
struct nic_ops
{
  int (*open)(struct nic *);
};
struct nic
{
  const struct nic_ops *ops;
  void *uio;
  int fd;
};

static int qedi_open(struct nic *n)
{
  n->uio = mmap(0, 4096, 3, 1, n->fd, 0);
  return n->uio != 0;
}

const struct nic_ops qedi_ops = {qedi_open};

int nic_loop(struct nic **nics, int count)
{
  for(int i = 0; i < count; ++i)
    nics[i]->ops->open(nics[i]);
  return 0;
}

static void *cached_file_name(int fd, size_t size)
{
  if(size > 4096)
    return 0;
  return mmap(0, size, 1, 2, fd, 0);
}

static void *create_default_tree(int fd)
{
  return cached_file_name(fd, 64);
}

static int _XimLocalOpenIM(int fd)
{
  return create_default_tree(fd) != 0;
}

int _XimFilterPropertyNotify(int *fds, int n)
{
  for(int i = 0; i < n; ++i)
    _XimLocalOpenIM(fds[i]);
  return 0;
}

struct bucket
{
  int fd;
  size_t length;
  void *base;
};

static void *apr_mmap_create(int fd, size_t size)
{
  if(size < 1)
    return 0;
  return mmap(0, size, 1, 2, fd, 0);
}

static void file_make_mmap(struct bucket *b)
{
  b->base = apr_mmap_create(b->fd, b->length);
}

int brigade_read(struct bucket *buckets, int n)
{
  for(int i = 0; i < n; ++i)
    file_make_mmap(&buckets[i]);
  return 0;
}
