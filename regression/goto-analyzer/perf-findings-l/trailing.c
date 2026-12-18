#include <stdio.h>
#include <stdlib.h>

void *palloc(size_t size);

// a variable-length datum: a 4-byte header and the data after it
struct varlena
{
  char vl_len_[4];
  char vl_dat[];
};

// a configured maximum with a ceiling: the default is 4096, not the ceiling
struct server
{
  int max_fds;
};

struct varlena *last;
struct server srv;
void **fdarray;

void read_blocks(FILE *f)
{
  char line[256];
  while(fgets(line, sizeof(line), f) != NULL)
  {
    struct varlena *v = palloc(8192 + sizeof(struct varlena));
    v->vl_len_[0] = line[0];
    v->vl_dat[0] = line[1];
    last = v;
  }
}

void setup(int argc, char **argv)
{
  srv.max_fds = 4096;
  if(argc > 1)
    srv.max_fds = atoi(argv[1]);
  if(srv.max_fds > 1048576)
    srv.max_fds = 1048576;
  fdarray = calloc(srv.max_fds, sizeof(void *));
}

int main(int argc, char **argv)
{
  setup(argc, argv);
  read_blocks(stdin);
  return 0;
}
