#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// CUPS's http_t (cups/http-private.h): the inline Authorization buffer is
// reset with a terminator and filled through a pointer member, so the
// element stores are no table
struct http
{
  int fd;
  char *authstring;
  char _authstring[256];
  struct http *next;
};

struct http *connections;

void http_set_auth(struct http *h, const char *s)
{
  h->_authstring[0] = '\0';
  h->authstring = h->_authstring;
  strcpy(h->authstring, s);
}

int main(int argc, char **argv)
{
  char line[256];
  while(fgets(line, sizeof(line), stdin) != NULL)
  {
    struct http *h = calloc(1, sizeof(struct http));
    http_set_auth(h, line);
    h->next = connections;
    connections = h;
  }
  return 0;
}
