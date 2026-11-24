#include <assert.h>

// krb5: glibc's fd_set as declared with _GNU_SOURCE
typedef struct
{
  long fds_bits[16];
} fd_set;
extern fd_set svc_fdset;
int fd_is_set(int fd);

// ghostscript: devices are declared as a gx_device
typedef struct gx_device_s
{
  int params_size;
  const char *dname;
} gx_device;
extern const gx_device gs_png48_device;
const gx_device *const gx_device_list[] = {&gs_png48_device, 0};
int embed_profile(const gx_device *dev);

// less: an enum declared as int
extern int term_init_done;
void init(void);
int is_init_done(void);

// accessed as declared here, not converted
extern unsigned int one;

int main(void)
{
  svc_fdset.fds_bits[0] |= 1L << 3;
  svc_fdset.fds_bits[1] = 1;
  assert(fd_is_set(3));
  assert(fd_is_set(64));
  assert(fd_is_set(4));

  assert(gx_device_list[0]->params_size > (int)sizeof(gx_device));
  assert(gx_device_list[0]->dname[4] == '8');
  assert(embed_profile(&gs_png48_device) == 1);
  assert(gx_device_list[0]->dname[4] == '4');

  assert(term_init_done == 0);
  init();
  assert(term_init_done == 1);
  term_init_done = 0;
  assert(!is_init_done());
  assert(term_init_done == 1);

  assert(one == 0x3f800000);
  assert(one == 1);

  return 0;
}
