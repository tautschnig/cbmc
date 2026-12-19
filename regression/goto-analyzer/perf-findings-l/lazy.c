#include <stdio.h>
#include <stdlib.h>

int epoll_wait(int epfd, void *events, int maxevents, int timeout);

// guvcview's audio effects (audio_fx.c): the echo state is allocated when
// the effect is first applied, once per effects context, not per buffer
struct echo
{
  int delay;
  double *buffer;
  int size;
  double decay;
  int pos;
  double gain;
};
struct audio_fx
{
  struct echo *ECHO;
  int rate;
};

// a connection's parser state, allocated on the first request of each
// connection: one per connection
struct parser
{
  char state;
  void *headers;
  char method;
  void *body;
  int length;
};
struct connection
{
  int fd;
  struct parser *parser;
  struct connection *next;
};

struct connection *connections;

void apply_echo(struct audio_fx *fx, double *samples, int n)
{
  if(fx->ECHO == NULL)
    fx->ECHO = calloc(1, sizeof(struct echo));
  fx->ECHO->pos = n;
}

void on_request(struct connection *c)
{
  if(c->parser == NULL)
    c->parser = calloc(1, sizeof(struct parser));
  c->parser->state = 1;
}

int main(void)
{
  struct audio_fx *fx = calloc(1, sizeof(struct audio_fx));
  double samples[1024];
  while(fread(samples, sizeof(double), 1024, stdin) == 1024)
    apply_echo(fx, samples, 1024);
  char events[64];
  for(;;)
  {
    int n = epoll_wait(3, events, 8, -1);
    for(int i = 0; i < n; ++i)
    {
      struct connection *c = calloc(1, sizeof(struct connection));
      c->fd = i;
      c->next = connections;
      connections = c;
      on_request(c);
    }
  }
  return 0;
}
