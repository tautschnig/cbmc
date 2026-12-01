// A threaded server: each worker thread accepts connections and serves a
// file per request.
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>

#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <unistd.h>

static char *table;

// mapped once at start-up: not per request
static void load_table(const char *path)
{
  int fd = open(path, O_RDONLY);
  table = mmap(NULL, 1 << 20, PROT_READ, MAP_PRIVATE, fd, 0);
  close(fd);
}

// a mapping per request, of any file of at least one byte
static void send_mapped(int client, int fd, size_t size)
{
  if(size < 1)
    return;
  char *data = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
  if(data == MAP_FAILED)
    return;
  write(client, data, size);
  munmap(data, size);
}

// a scratch buffer above glibc's mmap threshold per request
static void transform(int client)
{
  char *scratch = malloc(256 * 1024);
  if(scratch == NULL)
    return;
  read(client, scratch, 256 * 1024);
  write(client, scratch, 16);
  free(scratch);
}

// a huge buffer per request: always mapped
static void compress(int client)
{
  char *window = malloc(64 * 1024 * 1024);
  if(window != NULL)
    window[0] = 0;
  write(client, window, 1);
  free(window);
}

// small allocations per request: served by the arena
static void reply(int client)
{
  char *line = malloc(128);
  if(line == NULL)
    return;
  line[0] = 'x';
  write(client, line, 1);
  free(line);
}

// large mappings per request: the cost is amortised over the data
static void send_large(int client, int fd, size_t size)
{
  if(size < 4 * 1024 * 1024)
    return;
  char *data = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
  write(client, data, size);
  munmap(data, size);
}

static void handle(int client)
{
  char path[64];
  if(read(client, path, sizeof(path)) <= 0)
    return;
  int fd = open(path, O_RDONLY);
  struct stat st;
  fstat(fd, &st);
  send_mapped(client, fd, st.st_size);
  send_large(client, fd, st.st_size);
  close(fd);
  transform(client);
  compress(client);
  reply(client);
}

static void *worker(void *arg)
{
  int listener = *(int *)arg;
  for(;;)
  {
    int client = accept(listener, NULL, NULL);
    if(client < 0)
      continue;
    handle(client);
    close(client);
  }
  return NULL;
}

int main(int argc, char **argv)
{
  load_table(argv[1]);
  int listener = socket(AF_INET, SOCK_STREAM, 0);
  pthread_t threads[8];
  for(int i = 0; i < 8; ++i)
    pthread_create(&threads[i], NULL, worker, &listener);
  for(int i = 0; i < 8; ++i)
    pthread_join(threads[i], NULL);
  return 0;
}
