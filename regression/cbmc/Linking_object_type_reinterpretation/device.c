// ghostscript's devices: the members of every device type start with those of
// gx_device.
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
