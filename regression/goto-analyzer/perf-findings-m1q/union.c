// M1q with the other detector-only options: each prefix of a name kept per
// item (M1q), a reply written one byte at a time (S1), a front consumption
// of a buffer (F9c), and a strlen per iteration (F2), which the
// detector-only options do not report.
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// M1q: each prefix of a name, kept in an array that is returned
char **prefixes(const char *name, size_t n)
{
  char **result = malloc(n * sizeof *result);
  for(size_t i = 0; i < n; i++)
    result[i] = strndup(name, i + 1);
  return result;
}

// S1: the reply, one byte per system call
void reply(int client, const char *buf, size_t length)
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

// F2: strlen of a string the loop does not modify, per iteration
size_t count_spaces(const char *s)
{
  size_t spaces = 0;
  for(size_t i = 0; i < strlen(s); i++)
    spaces += s[i] == ' ';
  return spaces;
}

int main(void)
{
  return 0;
}
