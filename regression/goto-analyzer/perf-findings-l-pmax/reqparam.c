#include <stdint.h>
#include <stdlib.h>

// P-max: counts read from the message being parsed are not maxima

struct slot
{
  long id;
  void *data;
  char name[48];
};

struct ndr_pull;
int ndr_pull_uint32(struct ndr_pull *ndr, int flags, uint32_t *v);

// a request whose maximum the client sets (Samba's MS-WSP CRowSeekByBookmark)
struct wsp_crowseekbybookmark
{
  uint32_t maxret;
  struct slot *ascret;
};

void wsp_client_request(struct wsp_crowseekbybookmark *r)
{
  r->maxret = 100;
}

// generated NDR pull code: the array has the count of the message
int ndr_pull_wsp_crowseekbybookmark(
  struct ndr_pull *ndr,
  struct wsp_crowseekbybookmark *r)
{
  ndr_pull_uint32(ndr, 1, &r->maxret);
  r->ascret = calloc(r->maxret, sizeof(struct slot));
  return 0;
}

// a hand-written parser that receives the header into the struct
struct msg_header
{
  uint32_t max_items;
};
struct msg_header header;
int msg_recv(int fd, uint32_t *value);
struct slot *items;

void send_defaults(void)
{
  header.max_items = 64;
}

void parse_message(int fd)
{
  msg_recv(fd, &header.max_items);
  items = calloc(header.max_items, sizeof(struct slot));
}

// a maximum read from the configuration file (reported)
struct server_config
{
  int max_clients;
};
struct server_config config;
int read_config_int(const char *key, int *value);
struct slot *clients;

void server_init(void)
{
  config.max_clients = 512;
  read_config_int("max_clients", &config.max_clients);
  clients = calloc(config.max_clients, sizeof(struct slot));
}

int main(void)
{
  struct wsp_crowseekbybookmark r;
  wsp_client_request(&r);
  ndr_pull_wsp_crowseekbybookmark(NULL, &r);
  send_defaults();
  parse_message(0);
  server_init();
  return 0;
}
