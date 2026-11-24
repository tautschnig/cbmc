#include <assert.h>

// krb5's src/lib/rpc/svc.c, compiled with _GNU_SOURCE: glibc's fd_set then
// has the member fds_bits.
typedef struct
{
  long fds_bits[16];
} fd_set;
extern fd_set svc_fdset;
int fd_is_set(int fd);

// ghostscript's base/gconf.c declares every device as a gx_device.
typedef struct gx_device_s
{
  int params_size;
  const char *dname;
} gx_device;
extern const gx_device gs_png48_device;
const gx_device *const gx_device_list[] = {&gs_png48_device, 0};
int embed_profile(const gx_device *dev);

// less's main.c declares as int what screen.c defines as an enum.
extern int term_init_done;
void init(void);
int is_init_done(void);

// accessed as declared here, not converted
extern unsigned int one;
extern unsigned char low;

int main(void)
{
  svc_fdset.fds_bits[0] |= 1L << 3;
  svc_fdset.fds_bits[1] = 1;
  assert(fd_is_set(3));
  assert(fd_is_set(64));
  assert(fd_is_set(4));

  assert(gx_device_list[0]->params_size > (int)sizeof(gx_device));
  assert(gx_device_list[0]->dname[4] == '8');
  assert(embed_profile(gx_device_list[0]) == 1);
  assert(gx_device_list[0]->dname[4] == '4');

  assert(term_init_done == 0);
  init();
  assert(term_init_done == 1);
  term_init_done = 0;
  assert(!is_init_done());
  assert(term_init_done == 1);

  assert(one == 0x3f800000);
  assert(low == 0x78);
  assert(one == 1);

  return 0;
}
