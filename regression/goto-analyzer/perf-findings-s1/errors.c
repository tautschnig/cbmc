#include <errno.h>
#include <stddef.h>
#include <stdlib.h>
#include <unistd.h>

void consume(char c);

// a byte to standard error on an error path that leaves the loop
int process(const char *data, size_t n)
{
  for(size_t i = 0; i < n; i++)
  {
    if(data[i] == 0)
    {
      write(2, "!", 1);
      return -1;
    }
    consume(data[i]);
  }
  return 0;
}

// a byte to standard error before the program ends
void check_all(const char *data, size_t n)
{
  for(size_t i = 0; i < n; i++)
  {
    if(data[i] == 0)
    {
      write(2, "?", 1);
      abort();
    }
    consume(data[i]);
  }
}

// a write that is retried after a signal
static void put_byte(int fd, char c)
{
  while(write(fd, &c, 1) < 0 && errno == EINTR)
    ;
}

// one put_byte per element: the retry loop is not the loop over data
void save(int fd, const char *data, size_t n)
{
  for(size_t i = 0; i < n; i++)
    put_byte(fd, data[i]);
}

// a write that completes a partial transfer of the size it is given
static int write_all(int fd, const char *buffer, size_t size)
{
  while(size > 0)
  {
    ssize_t written = write(fd, buffer, size);
    if(written < 0)
      return -1;
    buffer += written;
    size -= (size_t)written;
  }
  return 0;
}

// two bytes per element through write_all
void save_pairs(int fd, const char (*pairs)[2], size_t n)
{
  for(size_t i = 0; i < n; i++)
    write_all(fd, pairs[i], 2);
}

// a buffered writer: the system call moves the buffered length
struct writer
{
  int fd;
  char buffer[4096];
  size_t used;
};

static void writer_put(struct writer *w, char c)
{
  if(w->used == sizeof w->buffer)
  {
    write(w->fd, w->buffer, w->used);
    w->used = 0;
  }
  w->buffer[w->used++] = c;
}

void save_buffered(struct writer *w, const char *data, size_t n)
{
  for(size_t i = 0; i < n; i++)
    writer_put(w, data[i]);
}
