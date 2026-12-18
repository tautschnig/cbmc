// The detector-only options of the memory classes with the others: a
// server that keeps every request in a global list (RT), reads each request
// whole into a growing buffer and scans it once (M1r), keeps each prefix of
// a name (M1q), keeps a padded record per input line (L-pad), looks up a
// constant user per request (X1), writes its reply one byte at a time (S1),
// consumes a buffer from its front (F9c) and calls strlen per iteration
// (F2).
#include <sys/socket.h>

#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct request
{
  struct request *next;
  char text[64];
};

// RT: every request is kept
static struct request *history;

// L-pad: 56 bytes with padding, 40 when sorted by alignment
struct record
{
  char kind;
  long id;
  char flag;
  long offset;
  char mark;
  long length;
  struct record *next;
};

static struct record *records;

static void read_records(FILE *f)
{
  char line[256];
  while(fgets(line, sizeof(line), f) != NULL)
  {
    struct record *r = malloc(sizeof(struct record));
    r->kind = line[0];
    r->next = records;
    records = r;
  }
}

// M1q: each prefix of a name, kept in an array that is returned
char **prefixes(const char *name, size_t n)
{
  char **result = malloc(n * sizeof *result);
  for(size_t i = 0; i < n; i++)
    result[i] = strndup(name, i + 1);
  return result;
}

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

// X1: the same user looked up per request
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
size_t consume(char *buf, size_t len)
{
  size_t count = 0;
  while(len > 0)
  {
    int n = parse_record(buf, len);
    if(n <= 0 || (size_t)n > len)
      break;
    memmove(buf, buf + n, len - n);
    len -= n;
    ++count;
  }
  return count;
}

// F2: strlen of a string the loop does not modify, per iteration
static int count_spaces(const char *s)
{
  int spaces = 0;
  for(size_t i = 0; i < strlen(s); ++i)
    spaces += s[i] == ' ';
  return spaces;
}

static void handle(int client)
{
  char buf[64];
  ssize_t length = read(client, buf, sizeof(buf) - 1);
  if(length <= 0 || owner_uid() < 0)
    return;
  buf[length] = 0;
  struct request *r = malloc(sizeof(struct request));
  memcpy(r->text, buf, sizeof(r->text));
  r->next = history;
  history = r;
  reply(client, buf, (size_t)count_spaces(buf));
  if(fields(client) == 0)
    consume(buf, (size_t)length);
}

int main(void)
{
  read_records(stdin);
  int listener = socket(AF_INET, SOCK_STREAM, 0);
  for(;;)
  {
    int client = accept(listener, NULL, NULL);
    if(client < 0)
      continue;
    handle(client);
    close(client);
  }
  return 0;
}
