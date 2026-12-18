// A server that reads each request whole into a growing buffer and then
// scans it once; and a one-shot read of standard input at start-up.
#include <sys/socket.h>

#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// Reads a whole request from the connection into a buffer that it grows.
static char *read_request(int fd, size_t *length)
{
  size_t size = 0, capacity = 1024;
  char *body = malloc(capacity);
  ssize_t n;
  while((n = recv(fd, body + size, capacity - size, 0)) > 0)
  {
    size += (size_t)n;
    if(size == capacity)
      body = realloc(body, capacity *= 2);
  }
  *length = size;
  return body;
}

static void handle(int fd)
{
  size_t length;
  char *body = read_request(fd, &length);
  unsigned long fields = 0;
  for(char *p = body; p < body + length; ++p)
    fields += *p == '&';
  char reply[32];
  int n = snprintf(reply, sizeof reply, "%lu\n", fields);
  write(fd, reply, (size_t)n);
  free(body);
  close(fd);
}

// The initial state, from standard input.
static unsigned long load_state(void)
{
  size_t size = 0, capacity = 1024;
  char *state = malloc(capacity);
  size_t n;
  while((n = fread(state + size, 1, capacity - size, stdin)) > 0)
  {
    size += n;
    if(size == capacity)
      state = realloc(state, capacity *= 2);
  }
  unsigned long entries = 0;
  for(size_t i = 0; i < size; ++i)
    entries += state[i] == '\n';
  free(state);
  return entries;
}

int main(void)
{
  unsigned long entries = load_state();
  int listener = socket(AF_INET, SOCK_STREAM, 0);
  struct pollfd fds[1] = {{listener, POLLIN, 0}};
  for(; entries > 0;)
  {
    if(poll(fds, 1, -1) <= 0)
      continue;
    int fd = accept(listener, NULL, NULL);
    if(fd >= 0)
      handle(fd);
  }
  return 0;
}
