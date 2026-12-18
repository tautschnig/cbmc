// The detector-only options with M1r: a request read whole into a growing
// buffer and scanned once (M1r), a reply written one byte at a time (S1),
// a strcat into the same buffer (F4) and a strlen per iteration (F2).
#include <sys/socket.h>

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// M1r: the whole request, then one pass over it
static unsigned long fields(int client)
{
  size_t size = 0, capacity = 1024;
  char *body = malloc(capacity);
  ssize_t n;
  while((n = read(client, body + size, capacity - size)) > 0)
  {
    size += (size_t)n;
    if(size == capacity)
      body = realloc(body, capacity *= 2);
  }
  unsigned long count = 0;
  for(size_t i = 0; i < size; ++i)
    count += body[i] == '&';
  free(body);
  return count;
}

// S1: the reply, one byte per system call
static void reply(int client, const char *buf, size_t length)
{
  for(size_t i = 0; i < length; ++i)
    write(client, buf + i, 1);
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

int main(void)
{
  int listener = socket(AF_INET, SOCK_STREAM, 0);
  char *parts[2] = {"a", "b"};
  char buf[4096];
  for(;;)
  {
    int client = accept(listener, NULL, NULL);
    if(client < 0)
      continue;
    ssize_t length = read(client, buf, sizeof(buf) - 1);
    if(length <= 0)
      continue;
    buf[length] = 0;
    reply(client, buf, (size_t)length);
    join(buf, parts, 2);
    if(fields(client) + count_spaces(buf) == 0)
      break;
    close(client);
  }
  return 0;
}
