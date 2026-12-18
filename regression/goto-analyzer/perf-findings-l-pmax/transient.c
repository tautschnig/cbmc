#include <stdlib.h>
#include <string.h>

// P-max: a slot per iteration of a loop bounded by a maximum only if the
// object outlives the iteration

struct slot
{
  long id;
  void *data;
  char name[48];
};

int max_modes = 100000;
int max_viewports = 4;
int max_frames = 64;
int max_streams = 16;
int max_conns = 1024;

void use(void *p);

// --- freed in the same call (not reported) ---

// a scratch buffer per probed mode (hashcat's hash_info_single)
void info_single(int mode)
{
  char *buf = malloc(16777216);
  buf[0] = (char)mode;
  use(buf);
  free(buf);
}

// objects stored into a parameter's members and freed by a destroy
// function in the same call (hashcat's autodetect_hashmode_test)
struct hashes
{
  struct slot *digests;
  struct slot *salts;
};

void autodetect_destroy(
  struct hashes *h,
  struct slot *digest,
  struct slot *salt)
{
  free(digest);
  free(salt);
  h->digests = NULL;
  h->salts = NULL;
}

void autodetect_test(struct hashes *h)
{
  struct slot *digest = calloc(1, sizeof(struct slot));
  struct slot *salt = calloc(1, sizeof(struct slot));
  h->digests = digest;
  h->salts = salt;
  use(h);
  autodetect_destroy(h, digest, salt);
}

// scratch arrays in a local struct, freed at the end (gltron's drawCam)
struct mesh
{
  struct slot *vertices;
  struct slot *normals;
};

void draw_cam(int viewport)
{
  struct mesh m;
  m.vertices = malloc(1000 * sizeof(struct slot));
  m.normals = malloc(1000 * sizeof(struct slot));
  m.vertices[0].id = viewport;
  use(&m);
  free(m.vertices);
  free(m.normals);
}

// a stream and its buffers, closed in the same call (maqview's gz_open
// in load_map_index)
struct gz_stream
{
  char *path;
  struct slot *inbuf;
};

void gz_destroy(struct gz_stream *s)
{
  free(s->path);
  free(s->inbuf);
  free(s);
}

void gz_read_index(const char *path)
{
  struct gz_stream *s = malloc(sizeof(struct gz_stream));
  s->path = malloc(strlen(path) + 1);
  strcpy(s->path, path);
  s->inbuf = malloc(16 * sizeof(struct slot));
  use(s);
  gz_destroy(s);
}

// an object returned to the caller, which frees it (slurm's
// copy_job_record_to_job_desc)
struct job_desc
{
  struct slot *name;
};

struct job_desc *copy_job(int i)
{
  struct job_desc *d = malloc(sizeof(struct job_desc));
  d->name = malloc(sizeof(struct slot));
  d->name->id = i;
  return d;
}

// a calloc wrapper (cdrkit's _pcalloc): its calls are the sites
void *p_calloc(size_t n, size_t size)
{
  return calloc(n, size);
}

void end_case(int overlap)
{
  struct slot *pad = p_calloc(overlap, sizeof(struct slot));
  use(pad);
  free(pad);
}

int max_overlap = 32;

// --- per slot (reported) ---

// one connection object per slot, kept in an array
struct slot **conns;

// a stream per slot, returned and kept in the server's array (maqview's
// createViewServer with zropen)
struct zr_stream
{
  struct slot *window;
  int fd;
};
struct zr_stream **streams;

struct zr_stream *zr_open(int fd)
{
  struct zr_stream *zr = malloc(sizeof(struct zr_stream));
  zr->window = malloc(64 * sizeof(struct slot));
  zr->fd = fd;
  if(fd < 0)
  {
    free(zr->window);
    free(zr);
    return NULL;
  }
  return zr;
}

int main(void)
{
  for(int mode = 0; mode < max_modes; ++mode)
    info_single(mode);
  for(int mode = 0; mode < max_modes; ++mode)
  {
    struct hashes h;
    autodetect_test(&h);
  }
  for(int v = 0; v < max_viewports; ++v)
    draw_cam(v);
  for(int i = 0; i < max_streams; ++i)
    gz_read_index("index");
  for(int i = 0; i < max_frames; ++i)
  {
    struct job_desc *d = copy_job(i);
    use(d);
    free(d->name);
    free(d);
  }
  end_case(max_overlap);
  conns = calloc(max_conns, sizeof(struct slot *));
  for(int i = 0; i < max_conns; ++i)
    conns[i] = malloc(sizeof(struct slot));
  streams = calloc(max_streams, sizeof(struct zr_stream *));
  for(int i = 0; i < max_streams; ++i)
    streams[i] = zr_open(i);
  return 0;
}
