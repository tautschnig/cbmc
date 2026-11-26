// krb5: glibc's fd_set without feature macros
typedef struct
{
  long __fds_bits[16];
} fd_set;

fd_set svc_fdset;

int fd_is_set(int fd)
{
  return (svc_fdset.__fds_bits[fd / 64] & (1L << (fd % 64))) != 0;
}

// ghostscript: a device type extends the members of gx_device
typedef struct gx_device_s
{
  int params_size;
  const char *dname;
} gx_device;

typedef struct gx_device_png_s
{
  int params_size;
  const char *dname;
  int EmbedProfile;
} gx_device_png;

const gx_device_png gs_png48_device = {sizeof(gx_device_png), "png48", 1};

int embed_profile(const gx_device *dev)
{
  return ((const gx_device_png *)dev)->EmbedProfile;
}

// less
typedef enum lbool
{
  LFALSE,
  LTRUE
} lbool;

lbool term_init_done = LFALSE;

void init(void)
{
  term_init_done = 1;
}

int is_init_done(void)
{
  return term_init_done == LTRUE;
}

float one = 1.0f;
