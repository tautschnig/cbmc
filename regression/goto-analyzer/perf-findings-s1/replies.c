#include <sys/socket.h>

#include <poll.h>
#include <string.h>
#include <unistd.h>

struct shared
{
  char buf[1024];
};

extern struct shared *shm;

void handle(const char *data, ssize_t n);

// a device polled until it answers
static ssize_t dev_read(int fd, unsigned char *buf, size_t sz)
{
  ssize_t rd = 0;
  for(int to = 100; to > 0 && rd != -1; to--)
  {
    poll(NULL, 0, 10);
    rd = read(fd, buf, sz);
    if(rd > 0)
      return rd;
  }
  return -1;
}

// a reply without its 6-byte header
static int read_reply(int fd, unsigned char *buf, int len)
{
  ssize_t rd = 0;
  while(rd == 0)
    rd = dev_read(fd, buf, len);
  return rd > 6 ? (int)rd - 6 : 0;
}

// replies to older commands are read again until the expected one comes
int get_id(int fd)
{
  int i;
  write(fd, "di\1\0\1", 5);
again:
  if((i = read_reply(fd, (unsigned char *)shm->buf, 511)) > -1)
  {
    shm->buf[i] = '\0';
    if(strncmp("di", shm->buf, 2))
    {
      if(strncmp("@E", shm->buf, 2))
        goto again;
    }
    return 0;
  }
  return 1;
}

// old messages drained before the first command
void drain(int fd)
{
  unsigned char buf[256];
  for(ssize_t i = 1; i > 0;)
    i = dev_read(fd, buf, sizeof buf);
}

// one query per printer
void query_all(const int *fds, size_t n)
{
  for(size_t i = 0; i < n; i++)
    get_id(fds[i]);
}

// a search through the records of a file: a read per record
struct record
{
  char key[16];
  int value;
};

int find(int fd, const char *key)
{
  struct record r;
  while(read(fd, &r, sizeof r) == sizeof r)
  {
    if(strncmp(r.key, key, sizeof r.key) == 0)
      return r.value;
  }
  return -1;
}

// a line skipped a byte at a time
void skip_line(int fd)
{
  char c;
  while(read(fd, &c, 1) == 1 && c != '\n')
    ;
}

// messages that the loop processes
void serve(int s)
{
  char buf[256];
  ssize_t n;
  while((n = recv(s, buf, sizeof buf, 0)) > 0)
    handle(buf, n);
}
