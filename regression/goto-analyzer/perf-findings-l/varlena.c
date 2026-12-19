#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// unbound's waiting TCP queries (services/outside_network.c): the packet
// follows the struct in the same allocation
struct waiting_tcp
{
  struct waiting_tcp *next_waiting;
  int on_tcp_waiting_list;
  void *outnet;
  int id;
  void *pkt;
  int timeout;
  size_t pkt_len;
  struct waiting_tcp *write_wait_prev;
  struct waiting_tcp *write_wait_next;
  void *timer;
  void *addr;
  void *cb_arg;
};

// abcm2ps's user PostScript (subs.c): the text member is the start of a
// string allocated to fit
struct u_ps
{
  struct u_ps *next;
  char text[100000];
};

struct waiting_tcp *waiting;
struct u_ps *user_ps;

void query(const char *packet, size_t len)
{
  struct waiting_tcp *w = malloc(sizeof(struct waiting_tcp) + len);
  w->pkt = (char *)(w + 1);
  memcpy(w->pkt, packet, len);
  w->pkt_len = len;
  w->next_waiting = waiting;
  waiting = w;
}

void user_ps_add(const char *s)
{
  size_t l = strlen(s);
  struct u_ps *u = malloc(sizeof *u - sizeof u->text + l + 6);
  strcpy(u->text, s);
  u->next = user_ps;
  user_ps = u;
}

int main(void)
{
  char line[4096];
  while(fgets(line, sizeof(line), stdin) != NULL)
  {
    query(line, strlen(line));
    user_ps_add(line);
  }
  return 0;
}
