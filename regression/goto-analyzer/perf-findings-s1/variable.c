#include <sys/socket.h>

#include <stdio.h>
#include <string.h>
#include <unistd.h>

struct item
{
  const char *text;
  int value;
};

// a write per line of at most 255 characters
void copy_lines(FILE *in, int fd)
{
  char line[256];
  while(fgets(line, sizeof line, in) != NULL)
    write(fd, line, strlen(line));
}

// a message of at most 128 bytes per item
void send_items(int sock, const struct item *items, size_t n)
{
  char msg[128];
  for(size_t i = 0; i < n; i++)
  {
    int len = snprintf(msg, sizeof msg, "%d\n", items[i].value);
    send(sock, msg, (size_t)len, 0);
  }
}

static void put_string(int fd, const char *s)
{
  write(fd, s, strlen(s));
}

// a string literal per item, through a callee
void mark_items(int fd, size_t n)
{
  for(size_t i = 0; i < n; i++)
    put_string(fd, "item\n");
}

// a line per item to standard error, which has no buffer
void warn_items(const struct item *items, size_t n)
{
  char line[64];
  for(size_t i = 0; i < n; i++)
  {
    snprintf(line, sizeof line, "bad item %d\n", items[i].value);
    fputs(line, stderr);
  }
}

// strings of unknown size: not a finding
void write_texts(int fd, const struct item *items, size_t n)
{
  for(size_t i = 0; i < n; i++)
    write(fd, items[i].text, strlen(items[i].text));
}

// a buffer of 4 KiB per write: not small
void copy_blocks(FILE *in, int fd)
{
  char block[4096];
  size_t n;
  while((n = fread(block, 1, sizeof block, in)) > 0)
    write(fd, block, n);
}
