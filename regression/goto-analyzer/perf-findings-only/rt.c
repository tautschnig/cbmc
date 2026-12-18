// The detector-only option --perf-rt-only with the others: a server that
// keeps every request in a global list (RT), looks up a constant user per
// request (X1), writes its reply one byte at a time (S1) and calls strlen
// per iteration (F2).
#include <sys/socket.h>

#include <pwd.h>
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

static int owner_uid(void)
{
  struct passwd *pw = getpwnam("www-data");
  return pw == NULL ? -1 : (int)pw->pw_uid;
}

static void reply(int client, const char *buf, size_t length)
{
  for(size_t i = 0; i < length; ++i)
    write(client, buf + i, 1);
}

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
}

int main(void)
{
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
