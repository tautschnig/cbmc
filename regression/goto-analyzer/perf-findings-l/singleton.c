#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

// one live object at a time: the loop replaces the global's object
struct state
{
  char kind;
  long id;
  char flag;
  long offset;
  char mark;
  long length;
};

// one object per thread, found through pthread_getspecific
struct thread_globals
{
  char kind;
  long id;
  char flag;
  long offset;
  char mark;
  long length;
};

struct state *current;
pthread_key_t globals_key;

static struct thread_globals *globals_alloc(void)
{
  return calloc(1, sizeof(struct thread_globals));
}

struct thread_globals *get_globals(void)
{
  struct thread_globals *g = pthread_getspecific(globals_key);
  if(g == NULL)
  {
    g = globals_alloc();
    pthread_setspecific(globals_key, g);
  }
  return g;
}

void read_states(FILE *f)
{
  char line[256];
  while(fgets(line, sizeof(line), f) != NULL)
  {
    free(current);
    struct state *s = malloc(sizeof(struct state));
    s->kind = line[0];
    current = s;
    get_globals()->id++;
  }
}

int main(void)
{
  read_states(stdin);
  return 0;
}
