#include <sys/socket.h>

#include <netdb.h>
#include <stdio.h>
#include <string.h>

// a numeric host: no name resolution
static int connect_numeric(void)
{
  struct addrinfo hints, *res;
  memset(&hints, 0, sizeof(hints));
  hints.ai_flags = AI_NUMERICHOST;
  int r = getaddrinfo("127.0.0.1", "80", &hints, &res);
  if(r == 0)
    freeaddrinfo(res);
  return r;
}

static int connect_host(const char *host)
{
  struct addrinfo hints, *res;
  memset(&hints, 0, sizeof(hints));
  hints.ai_socktype = SOCK_STREAM;
  int r = getaddrinfo(host, "http", &hints, &res);
  if(r == 0)
    freeaddrinfo(res);
  return r;
}

int main(void)
{
  char line[256];
  int failures = 0;
  while(fgets(line, sizeof(line), stdin) != NULL)
  {
    // the same host for every line
    failures += connect_host("example.org") != 0;
    failures += connect_numeric() != 0;
  }
  // a host per line: one lookup per distinct host
  while(fgets(line, sizeof(line), stdin) != NULL)
    failures += connect_host(line) != 0;
  printf("%d\n", failures);
  return 0;
}
