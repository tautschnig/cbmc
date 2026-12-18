#include <stdlib.h>

// talloc objects that are freed on their own, as samba's in the first RT
// pilot: talloc contexts are not arenas, every object can be freed with its
// children. A temporary context freed on both paths (wins_hook.c), a
// connection object freed when the connection ends (service_stream.c), a
// tevent request freed in its callback (messages.c), and a buffer member
// freed per request are not retained; a temporary context that an error
// return does not free (dsdb/common/util.c) is.

typedef void TALLOC_CTX;
void *talloc_named_const(const void *context, unsigned long size, char *n);
void *_talloc_zero(const void *ctx, unsigned long size, const char *name);
void *_talloc_array(const void *ctx, unsigned long el, unsigned count, char *n);
int _talloc_free(void *ptr, const char *location);
int event_add_handler(int fd, void (*handler)(int));
int epoll_wait(int epfd, void *events, int maxevents, int timeout);

struct tevent_context
{
  int fd;
};
struct tevent_context *ev_ctx; // the process's event context

int lookup_reference(TALLOC_CTX *mem_ctx, int key, char **out);

// samba's samdb_reference_dn_is_our_ntdsa: the error return leaks tmp_ctx
int reference_is_ours(int key)
{
  // RT-pool, with a note: not freed on the error return
  TALLOC_CTX *tmp_ctx = talloc_named_const(ev_ctx, 0, "tmp");
  if(tmp_ctx == NULL)
    return -1;
  char *dn;
  int ret = lookup_reference(tmp_ctx, key, &dn);
  if(ret != 0)
    return ret;
  ret = dn[0] == 'x';
  _talloc_free(tmp_ctx, "");
  return ret;
}

// samba's wins_hook: freed on both paths
void call_hook(int key)
{
  // negative: freed on every path
  TALLOC_CTX *tmp_mem = talloc_named_const(ev_ctx, 0, "hook");
  if(!tmp_mem)
    goto failed;
  char *cmd = _talloc_array(tmp_mem, 1, 64, "char");
  if(!cmd)
    goto failed;
  cmd[0] = key;
  _talloc_free(tmp_mem, "");
  return;
failed:
  _talloc_free(tmp_mem, "");
}

// samba's stream connections: freed when the connection ends
struct stream_connection
{
  struct tevent_context *ev;
  int fd;
};

void stream_terminate_connection(struct stream_connection *srv_conn)
{
  _talloc_free(srv_conn, "");
}

struct stream_connection *the_conns[64];

static void stream_new_connection(int fd)
{
  // negative: freed by stream_terminate_connection
  struct stream_connection *srv_conn =
    _talloc_zero(ev_ctx, sizeof(struct stream_connection), "conn");
  if(srv_conn == NULL)
    return;
  srv_conn->ev = ev_ctx;
  srv_conn->fd = fd;
  the_conns[fd & 63] = srv_conn;
}

static void stream_io_handler(int fd)
{
  struct stream_connection *c = the_conns[fd & 63];
  if(fd < 0)
    stream_terminate_connection(c);
}

// tevent requests: freed in their callbacks
struct tevent_req
{
  void (*fn)(struct tevent_req *);
  void *data;
};

struct tevent_req *tevent_req_create(TALLOC_CTX *mem_ctx, unsigned long size)
{
  struct tevent_req *req =
    _talloc_zero(mem_ctx, sizeof(struct tevent_req), "req");
  return req;
}

void tevent_req_set_callback(
  struct tevent_req *req,
  void (*fn)(struct tevent_req *));

static void read_done(struct tevent_req *subreq)
{
  _talloc_free(subreq, "");
}

static void start_read(int fd)
{
  // negative: freed in read_done
  struct tevent_req *req = tevent_req_create(ev_ctx, 16);
  tevent_req_set_callback(req, read_done);
}

// a buffer of a long-lived object, freed per request
struct session
{
  char *buf;
};
struct session *the_session;

static void session_reply(int fd)
{
  // negative: the member is freed per request
  the_session->buf = _talloc_array(ev_ctx, 1, 256, "char");
  the_session->buf[0] = fd;
  _talloc_free(the_session->buf, "");
  the_session->buf = NULL;
}

struct record
{
  int fd;
};

static void on_request(int fd)
{
  reference_is_ours(fd);
  call_hook(fd);
  stream_new_connection(fd);
  stream_io_handler(fd);
  start_read(fd);
  session_reply(fd);
  // RT-pool: a record per request in the process's context, never freed
  struct record *r = _talloc_zero(ev_ctx, sizeof(struct record), "record");
  r->fd = fd;
}

int main(void)
{
  ev_ctx = calloc(1, sizeof(struct tevent_context));
  the_session = calloc(1, sizeof(struct session));
  event_add_handler(0, on_request);
  char events[64];
  while(epoll_wait(0, events, 1, -1) >= 0)
  {
  }
  return 0;
}
