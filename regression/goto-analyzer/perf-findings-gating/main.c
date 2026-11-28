#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// Large: the trip count (parameter n of an exported function) and the
// traversed string (a parameter) can both grow with the input.
size_t total_length(const char *prefix, const char **names, int n)
{
  size_t total = 0;
  for(int i = 0; i < n; i++)
    total += strlen(prefix) + strlen(names[i]);
  return total;
}

// Large: the loop runs until read() reports the end of the input, and the
// block grows by what was read.
char *slurp(int fd, size_t *length)
{
  char chunk[512];
  char *data = NULL;
  size_t size = 0;
  ssize_t got;
  while((got = read(fd, chunk, sizeof chunk)) > 0)
  {
    data = realloc(data, size + (size_t)got);
    memcpy(data + size, chunk, (size_t)got);
    size += (size_t)got;
  }
  *length = size;
  return data;
}

// Small: a counting loop with a constant bound.
void fill_table(char *buf)
{
  for(int i = 0; i < 200; i++)
    strcat(buf, "x");
}

// Small: the traversed line is a buffer of 256 bytes.
int count_spaces(FILE *f)
{
  char line[256];
  int count = 0;
  while(fgets(line, sizeof line, f) != NULL)
  {
    for(size_t i = 0; i < strlen(line); i++)
      count += line[i] == ' ';
  }
  return count;
}

// Small: a file-local function whose only caller passes a constant.
static void repeat(char *buf, const char *s, int times)
{
  for(int i = 0; i < times; i++)
    strcat(buf, s);
}

void banner(char *buf)
{
  repeat(buf, "=", 300);
}

// Unknown: the trip count comes from a function without a body.
int item_count(void);

void build(char *buf, const char *item)
{
  int n = item_count();
  for(int i = 0; i < n; i++)
    strcat(buf, item);
}

// Unknown: a retry loop, which exits when the result is no longer the
// status -11 (EAGAIN); the number of retries does not grow with the input.
int send_all(int fd, const char *message)
{
  int rc;
  int tries = 0;
  do
  {
    rc = (int)write(fd, message, strlen(message));
    tries++;
  } while(rc == -11);
  return tries;
}

// Large: a loop over the elements an iterator returns, until it returns
// NULL; the list is a parameter of an exported function.
struct item
{
  struct item *next;
  const char *name;
};

static struct item *next_item(struct item *i)
{
  return i->next;
}

size_t prefixed_length(struct item *list, const char *prefix)
{
  size_t total = 0;
  for(struct item *i = list; i != NULL; i = next_item(i))
    total += strlen(prefix) + strlen(i->name);
  return total;
}
