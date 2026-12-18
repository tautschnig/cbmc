#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int asprintf(char **strp, const char *fmt, ...);

// Positive: each prefix of a string, kept in an array that is returned.
char **all_prefixes(const char *s, size_t n)
{
  char **prefixes = malloc(n * sizeof *prefixes);
  for(size_t i = 0; i < n; i++)
    prefixes[i] = strndup(s, i + 1);
  return prefixes;
}

// Positive: a copy of a growing path per element (list nodes).
struct entry
{
  char *path;
  struct entry *next;
};

struct entry *path_entries(char **components, int n)
{
  char *buf = malloc(4096);
  size_t len = 0;
  struct entry *head = NULL;
  buf[0] = '\0';
  for(int i = 0; i < n; i++)
  {
    size_t c = strlen(components[i]);
    buf[len] = '/';
    memcpy(buf + len + 1, components[i], c);
    len += c + 1;
    buf[len] = '\0';
    struct entry *e = malloc(sizeof *e);
    e->path = strdup(buf);
    e->next = head;
    head = e;
  }
  return head;
}

// Positive: a snapshot of a buffer that a callee grows, per item.
struct buffer
{
  char *data;
  size_t len;
  size_t cap;
};

void buffer_add(struct buffer *b, char c)
{
  if(b->len + 2 > b->cap)
  {
    b->cap = 2 * b->cap + 2;
    b->data = realloc(b->data, b->cap);
  }
  b->data[b->len] = c;
  b->len = b->len + 1;
  b->data[b->len] = '\0';
}

void snapshots(struct buffer *b, const char *input, size_t n, char **out)
{
  for(size_t i = 0; i < n; i++)
  {
    buffer_add(b, input[i]);
    char *copy = malloc(b->len + 1);
    memcpy(copy, b->data, b->len + 1);
    out[i] = copy;
  }
}

// Positive: each node keeps the full path of its suffix (jackson-core's
// JsonPointer before 2.14): the copy extends the previous node's path.
struct context
{
  const char *name;
  struct context *parent;
};

struct pnode
{
  char *full;
  const char *name;
  struct pnode *next;
};

static char *join_path(const char *name, const char *rest)
{
  size_t a = strlen(name);
  size_t b = rest != NULL ? strlen(rest) : 0;
  char *p = malloc(a + b + 2);
  p[0] = '/';
  memcpy(p + 1, name, a);
  if(rest != NULL)
    memcpy(p + 1 + a, rest, b);
  p[a + b + 1] = '\0';
  return p;
}

struct pnode *pointer_for_path(struct context *c)
{
  struct pnode *tail = NULL;
  for(; c != NULL; c = c->parent)
  {
    struct pnode *n = malloc(sizeof *n);
    n->full = join_path(c->name, tail != NULL ? tail->full : NULL);
    n->name = c->name;
    n->next = tail;
    tail = n;
  }
  return tail;
}

// Positive: each string extends the previous one (asprintf), kept per item.
char **cumulative(char **parts, int n)
{
  char **out = malloc(n * sizeof *out);
  char *prev = "";
  for(int i = 0; i < n; i++)
  {
    char *s;
    asprintf(&s, "%s/%s", prev, parts[i]);
    out[i] = s;
    prev = s;
  }
  return out;
}

// Positive, freed only after the loop: the peak is still quadratic.
size_t prefix_bytes(const char *s, size_t n)
{
  char **p = malloc(n * sizeof *p);
  size_t total = 0;
  for(size_t i = 0; i < n; i++)
    p[i] = strndup(s, i + 1);
  for(size_t i = 0; i < n; i++)
  {
    total += strlen(p[i]);
    free(p[i]);
  }
  free(p);
  return total;
}

// Negative: each node shares the prefix through a pointer to its parent.
struct snode
{
  char *name;
  struct snode *parent;
};

struct snode *shared_prefix(struct context *c)
{
  struct snode *tail = NULL;
  for(; c != NULL; c = c->parent)
  {
    struct snode *n = malloc(sizeof *n);
    n->name = strdup(c->name);
    n->parent = tail;
    tail = n;
  }
  return tail;
}

// Negative: the copy is freed in the same iteration.
void print_prefixes(const char *s, size_t n)
{
  for(size_t i = 0; i < n; i++)
  {
    char *p = strndup(s, i + 1);
    puts(p);
    free(p);
  }
}

// Negative: the copy replaces the previous one in the same location.
struct state
{
  char *last;
};

void last_prefix(struct state *st, const char *s, size_t n)
{
  for(size_t i = 0; i < n; i++)
  {
    free(st->last);
    st->last = strndup(s, i + 1);
  }
}

// Negative: copies of the items of a buffer of strings (a cursor moved by
// a variable amount selects disjoint items, not suffixes).
char **split_all(char *buf, size_t size, int *count)
{
  char **out = malloc(size * sizeof *out);
  int n = 0;
  for(char *p = buf; p < buf + size; p += strlen(p) + 1)
    out[n++] = strdup(p);
  *count = n;
  return out;
}

// Negative: the buffer is overwritten in every iteration.
void labels(char **parts, int n, char **out)
{
  char buf[256];
  for(int i = 0; i < n; i++)
  {
    strcpy(buf, parts[i]);
    strcat(buf, ":");
    out[i] = strdup(buf);
  }
}

// Positive: each directory prefix of a path (`a`, `a/b`, `a/b/c`).
char **directory_prefixes(const char *path, int *count)
{
  char **out = malloc(strlen(path) * sizeof *out);
  int n = 0;
  for(const char *p = path; *p != '\0'; p++)
  {
    if(*p == '/')
      out[n++] = strndup(path, (size_t)(p - path));
  }
  *count = n;
  return out;
}

// Negative: a copy of each item of an array.
char **copy_all(char **items, int n)
{
  char **out = malloc(n * sizeof *out);
  for(int i = 0; i < n; i++)
    out[i] = strdup(items[i]);
  return out;
}

// Negative: the fields of a line (the start moves to each field).
char **fields(const char *line, int *count)
{
  char **out = malloc(strlen(line) * sizeof *out);
  int n = 0;
  const char *start = line;
  for(const char *p = line; *p != '\0'; p++)
  {
    if(*p == ',')
    {
      out[n++] = strndup(start, (size_t)(p - start));
      start = p + 1;
    }
  }
  *count = n;
  return out;
}

// Negative: one array that grows by reallocation.
char **append_all(char **items, int n)
{
  char **out = NULL;
  int cap = 0;
  for(int i = 0; i < n; i++)
  {
    if(i == cap)
    {
      cap += 16;
      if(out == NULL)
        out = malloc(cap * sizeof *out);
      else
        out = realloc(out, cap * sizeof *out);
    }
    out[i] = items[i];
  }
  return out;
}

// Negative: a copy of each string of a NULL-terminated list, through a
// cursor.
char **copy_list(char **list, size_t n)
{
  char **out = malloc((n + 1) * sizeof *out);
  char **k = out;
  for(char **l = list; *l != NULL; l++)
    *k++ = strdup(*l);
  *k = NULL;
  return out;
}

// Negative: a copy of each string argument (va_arg advances a member of
// the va_list).
#include <stdarg.h>
char **copy_arguments(const char *first, ...)
{
  char **out = malloc(64 * sizeof *out);
  size_t n = 0;
  va_list ap;
  va_start(ap, first);
  for(const char *s = first; s != NULL && n < 63; s = va_arg(ap, const char *))
    out[n++] = strdup(s);
  va_end(ap);
  out[n] = NULL;
  return out;
}

// Negative: the fields of a line, each ended with a zero byte in place.
char **split_in_place(char *line, int *count)
{
  char **out = malloc((strlen(line) + 1) * sizeof *out);
  int n = 0;
  char *field = line;
  for(char *p = line;; p++)
  {
    if(*p == ',' || *p == '\0')
    {
      int last = *p == '\0';
      *p = '\0';
      out[n++] = strdup(field);
      field = p + 1;
      if(last)
        break;
    }
  }
  *count = n;
  return out;
}

// A bounded copy behind a wrapper that is named after what it wraps.
char *my_strndup(const char *s, size_t n, const char *file, int line)
{
  const char *p;
  for(p = s; p < s + n && *p != '\0'; p++)
    ;
  size_t length = (size_t)(p - s);
  char *copy = malloc(length + 1);
  if(copy == NULL)
  {
    fprintf(stderr, "%s:%d: out of memory\n", file, line);
    exit(1);
  }
  memcpy(copy, s, length);
  copy[length] = '\0';
  return copy;
}

// Negative: the fields of a line through the wrapper.
char **wrapped_fields(const char *line, int *count)
{
  char **out = malloc((strlen(line) + 1) * sizeof *out);
  int n = 0;
  const char *start = line;
  for(const char *p = line; *p != '\0'; p++)
  {
    if(*p == ',')
    {
      out[n++] = my_strndup(start, (size_t)(p - start), "main.c", 0);
      start = p + 1;
    }
  }
  *count = n;
  return out;
}

// Negative: a name with a number per item (the number's digits do not grow
// with the iterations in proportion).
char **numbered(int n)
{
  char **out = malloc(n * sizeof *out);
  for(int i = 0; i < n; i++)
    asprintf(&out[i], "item%d", i);
  return out;
}

static char *cat2(const char *a, const char *b)
{
  char *r = malloc(strlen(a) + strlen(b) + 1);
  strcpy(r, a);
  strcat(r, b);
  return r;
}

// Negative (outer loop): a list that the inner loop extends and the outer
// loop resets to a new copy, without the old list, in every iteration.
void layer_lists(char ***names, int n, int m, char **out)
{
  char *list;
  for(int i = 0; i < n; i++)
  {
    list = cat2("", names[i][0]);
    for(int j = 1; j < m; j++)
      list = cat2(list, names[i][j]);
    out[i] = cat2("layer: ", list);
  }
}

typedef struct apr_pool_t apr_pool_t;
char *apr_psprintf(apr_pool_t *pool, const char *format, ...);
void apr_pool_clear(apr_pool_t *pool);

// Positive: a document extended per layer in a pool, which keeps every
// intermediate string until the pool is cleared (mapcache's demo page).
char *capabilities(apr_pool_t *pool, char **layers, int n)
{
  char *caps = "";
  for(int i = 0; i < n; i++)
    caps = apr_psprintf(pool, "%s%s", caps, layers[i]);
  return caps;
}

// Negative: the same in a pool that the loop clears in every iteration.
void print_paths(apr_pool_t *scratch, char **names, int n)
{
  char *path = "";
  for(int i = 0; i < n; i++)
  {
    path = apr_psprintf(scratch, "%s/%s", path, names[i]);
    puts(path);
    apr_pool_clear(scratch);
  }
}

struct arena
{
  char **blocks;
  size_t count;
};

// A copy into an arena that grows by one block per call: named after
// strdup, but the string is the second parameter (binutils'
// `_bfd_elf_attr_strdup(abfd, s)`).
char *arena_strdup(struct arena *a, const char *s)
{
  char *copy = strdup(s);
  a->blocks = realloc(a->blocks, (a->count + 1) * sizeof *a->blocks);
  a->blocks[a->count++] = copy;
  return copy;
}

// Negative: a copy of each element of an array into the arena (the
// arena grows, the copies do not: binutils' oav1_copy_attributes).
void copy_attributes(struct arena *a, char **in, char **out, int n)
{
  for(int i = 0; i < n; i++)
    out[i] = arena_strdup(a, in[i]);
}

wchar_t *ustrdup(wchar_t const *s);

// Positive: each suffix of a wide-character string, copied by a strdup for
// wide strings (halibut's `ustrdup`).
void wide_suffixes(wchar_t **out, const wchar_t *text, int n)
{
  for(int i = 0; i < n; i++)
    out[i] = ustrdup(text + i);
}

int main(void)
{
  return 0;
}
