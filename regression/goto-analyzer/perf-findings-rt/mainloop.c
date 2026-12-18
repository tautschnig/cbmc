#include <stdlib.h>

// The callees of a main loop: rsyslog's mainloop is called once by main,
// so the set-up rule (main outside its loops, and functions only such
// calls reach) made it set-up, and with it processImInternal, which
// mainloop calls in its loop, and iminternalRemoveMsg, which drains the
// queue of internal messages on every wake-up. The queue's pop then read
// as end-of-life. The callees in the loops of a function that runs once
// run per iteration; the callees in the loops of a configuration function
// are still set-up.

int event_add_handler(int fd, void (*handler)(int));
int pthread_cond_wait(void *cond, void *mutex);
char *config_line(int i);

struct msg
{
  struct msg *next;
  int fd;
};
struct msg *internal_msgs; // negative: drained by the main loop
struct msg *options;       // negative: filled while reading the config
struct msg *clients;       // RT-ins: filled per accepted client
int finished;

// iminternal.c: called per request
static void internal_add_msg(int fd)
{
  struct msg *m = malloc(sizeof(struct msg));
  m->fd = fd;
  m->next = internal_msgs;
  internal_msgs = m;
}

static int internal_remove_msg(struct msg **pm)
{
  struct msg *m = internal_msgs;
  if(m == NULL)
    return 0;
  internal_msgs = m->next;
  *pm = m;
  return 1;
}

static void process_internal(void)
{
  struct msg *m;
  while(internal_remove_msg(&m))
    free(m);
}

static void mainloop(void)
{
  do
  {
    pthread_cond_wait(0, 0);
    process_internal();
  } while(!finished);
}

static void on_request(int fd)
{
  internal_add_msg(fd);
}

// a configuration function: the callees of its loop are set-up
static void add_option(int i)
{
  struct msg *o = malloc(sizeof(struct msg));
  o->fd = i;
  o->next = options;
  options = o;
}

static void read_config(void)
{
  for(int i = 0; config_line(i) != NULL; ++i)
    add_option(i);
}

// a server loop of a function that main calls once
static void handle_client(int fd)
{
  struct msg *c = malloc(sizeof(struct msg));
  c->fd = fd;
  c->next = clients;
  clients = c;
}

int accept(int fd, void *addr, void *len);

static void serve(void)
{
  int fd;
  while((fd = accept(0, 0, 0)) >= 0)
    handle_client(fd);
}

int main(void)
{
  read_config();
  event_add_handler(0, on_request);
  serve();
  mainloop();
  return 0;
}
