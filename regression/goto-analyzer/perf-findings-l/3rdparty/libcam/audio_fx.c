// deepin-screen-recorder's vendored camera library (3rdparty/libcam):
// called from the program's C++ code, which the model may lack
struct fx_delay
{
  int buff_size;
  double *delayBuff1;
  int delayIndex;
  double *delayBuff2;
};

struct fx_delay *audio_fx_delay_new(void)
{
  struct fx_delay *d = malloc(sizeof(struct fx_delay));
  d->buff_size = 1024;
  return d;
}
