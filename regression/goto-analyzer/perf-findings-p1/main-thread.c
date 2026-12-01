// The main thread maps per request; a helper thread only logs. The mapping
// contends with the helper's page faults, not with other mappings: unknown
// size category. sbrk(0) only reads the break.
#include <sys/mman.h>
#include <sys/socket.h>

#include <pthread.h>
#include <stddef.h>
#include <unistd.h>

static void *logger(void *arg)
{
  for(;;)
    write(2, "tick\n", 5);
  return arg;
}

static void serve(int client, int fd, size_t size)
{
  if(size < 1)
    return;
  char *data = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
  write(client, data, size);
  munmap(data, size);
  void *top = sbrk(0);
  write(client, &top, sizeof(top));
}

int main(void)
{
  pthread_t helper;
  pthread_create(&helper, NULL, logger, NULL);
  int listener = socket(AF_INET, SOCK_STREAM, 0);
  for(;;)
  {
    int client = accept(listener, NULL, NULL);
    serve(client, 3, 100);
    close(client);
  }
}
