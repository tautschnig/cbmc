// The detector-only options: a threaded server with a mapping per request
// (P1), a write under a global lock (C1), a user lookup with a constant key
// per request (X1), a reply written one byte at a time (S1), a front
// consumption of a buffer (F9c), and a strcat into the same buffer (F4) and
// a strlen per iteration (F2), which the detector-only options do not
// report.
#include <sys/mman.h>
#include <sys/socket.h>

#include <pthread.h>
#include <pwd.h>
#include <string.h>
#include <unistd.h>

static pthread_mutex_t log_lock;

// P1: a mapping of any file of at least one byte per request
static void send_mapped(int client, int fd, size_t size)
{
  if(size < 1)
    return;
  char *data = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
  if(data == MAP_FAILED)
    return;
  write(client, data, size);
  munmap(data, size);
}

// C1: a write under a global lock
static void log_line(int fd, const char *line, size_t length)
{
  pthread_mutex_lock(&log_lock);
  write(fd, line, length);
  pthread_mutex_unlock(&log_lock);
}

// X1: the account of a constant user, looked up per request
static int owner_uid(void)
{
  struct passwd *pw = getpwnam("www-data");
  return pw == NULL ? -1 : (int)pw->pw_uid;
}

// S1: the reply, one byte per system call
static void reply(int client, const char *buf, size_t length)
{
  for(size_t i = 0; i < length; ++i)
    write(client, buf + i, 1);
}

static int parse_record(const char *buf, size_t len)
{
  return len > 0 && buf[0] != 0 ? 1 + buf[0] % 16 : 0;
}

// F9c: each record moves the rest of the buffer to its start
static size_t consume(char *buf, size_t len)
{
  size_t records = 0;
  while(len > 0)
  {
    int n = parse_record(buf, len);
    if(n <= 0 || (size_t)n > len)
      break;
    memmove(buf, buf + n, len - n);
    len -= n;
    ++records;
  }
  return records;
}

// F4: strcat into the same buffer
static void join(char *buffer, char **parts, int n)
{
  buffer[0] = 0;
  for(int i = 0; i < n; i++)
    strcat(buffer, parts[i]);
}

// F2: strlen of a string the loop does not modify, per iteration
static int count_spaces(const char *s)
{
  int spaces = 0;
  for(size_t i = 0; i < strlen(s); ++i)
    spaces += s[i] == ' ';
  return spaces;
}

static void handle(int client, char **parts, int n)
{
  char buf[4096];
  ssize_t length = read(client, buf, sizeof(buf));
  if(length <= 0 || owner_uid() < 0)
    return;
  reply(client, buf, (size_t)length);
  consume(buf, (size_t)length);
  join(buf, parts, n);
  log_line(2, buf, (size_t)count_spaces(buf));
  send_mapped(client, 3, (size_t)length);
}

static void *worker(void *arg)
{
  int listener = *(int *)arg;
  char *parts[2] = {"a", "b"};
  for(;;)
  {
    int client = accept(listener, NULL, NULL);
    if(client < 0)
      continue;
    handle(client, parts, 2);
    close(client);
  }
  return NULL;
}

int main(void)
{
  int listener = socket(AF_INET, SOCK_STREAM, 0);
  pthread_t threads[8];
  for(int i = 0; i < 8; ++i)
    pthread_create(&threads[i], NULL, worker, &listener);
  for(int i = 0; i < 8; ++i)
    pthread_join(threads[i], NULL);
  return 0;
}
