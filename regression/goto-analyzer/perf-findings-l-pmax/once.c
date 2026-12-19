#include <stdio.h>
#include <stdlib.h>

// P-max: an allocation under an allocate-once static flag is made once,
// not once per iteration of a loop bounded by a maximum

struct release
{
  void *address;
  void (*func)(struct release *);
  long attr;
};

struct slot
{
  long id;
  void *data;
  char name[48];
};

int max_buffers_hint = 64;
static int memory_overflowed = 0;
struct release *new_release_info;
struct slot *new_memory;

// OpenBLAS's blas_memory_alloc: the overflow arrays are allocated once,
// when the precompiled buffers run out
void *memory_alloc(int position)
{
  if(position < 32)
    return NULL;
  if(memory_overflowed)
    goto allocation;
  fprintf(stderr, "precompiled buffers exceeded\n");
  memory_overflowed = 1;
  new_release_info = malloc(512 * sizeof(struct release));
  new_memory = malloc(512 * sizeof(struct slot));
allocation:
  return &new_memory[position - 32];
}

// a slot allocated per iteration and kept, after a set-up block under a
// static flag (reported: the flag does not guard the allocation, as in
// ckermit's z_open)
struct slot **per_thread;
static int inited = 0;

void alloc_per_thread(int i)
{
  if(!inited)
  {
    inited = 1;
    fprintf(stderr, "first slot\n");
  }
  per_thread[i] = malloc(sizeof(struct slot));
}

int main(void)
{
  char line[256];
  per_thread = calloc(max_buffers_hint, sizeof(struct slot *));
  while(fgets(line, sizeof(line), stdin) != NULL)
  {
    for(int i = 0; i < max_buffers_hint; ++i)
    {
      memory_alloc(i);
      alloc_per_thread(i);
    }
  }
  return 0;
}
