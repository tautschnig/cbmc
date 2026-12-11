#include <sys/types.h>

#include <grp.h>
#include <netdb.h>
#include <pwd.h>
#include <stddef.h>

struct descriptor
{
  int fd;
  void (*read_cb)(void *);
  void *data;
};

// cupsdReadClient: a request checks the account of the requester
static void read_client(void *data)
{
  (void)data;
  getpwnam("lp");
}

// cupsdAcceptClient: a connection resolves the local names
static void accept_client(void *data)
{
  struct addrinfo *list = 0;
  (void)data;
  getaddrinfo("localhost", "631", 0, &list);
  getservbyname("ipp", "tcp");
  gethostbyname("localhost");
}

struct descriptor *descriptors[64];

void add_descriptor(int i, int reading)
{
  descriptors[i]->read_cb = reading ? read_client : accept_client;
}

// cupsdDoSelect: one read callback per ready descriptor
void do_select(int ready)
{
  for(int i = 0; i < ready; i++)
    descriptors[i]->read_cb(descriptors[i]->data);
}

// cupsdGetPrivateAttrs: the account and a group of the requester
static int private_attrs(void)
{
  return getpwnam("lp") != 0 && getgrnam("lpadmin") != 0;
}

// get_jobs: the account and a group per job
int get_jobs(int jobs)
{
  int count = 0;
  for(int i = 0; i < jobs; i++)
    count += private_attrs();
  return count;
}
