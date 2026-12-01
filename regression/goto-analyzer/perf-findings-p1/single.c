// A server with one process and one thread: a mapping per request does not
// serialise threads on the address space lock.
#include <sys/mman.h>
#include <sys/socket.h>

#include <stddef.h>
#include <unistd.h>

static void serve(int client, int fd, size_t size)
{
  if(size == 0)
    return;
  char *data = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
  write(client, data, size);
  munmap(data, size);
}

int main(void)
{
  int listener = socket(AF_INET, SOCK_STREAM, 0);
  for(;;)
  {
    int client = accept(listener, NULL, NULL);
    serve(client, 3, 100);
    close(client);
  }
}
