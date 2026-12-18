// Consumers of a whole input: GLib's markup parser and g_print, an opaque
// parser whose result is a new object, and records walked by an offset that
// grows by each record's length.
#include <stdio.h>
#include <stdlib.h>

typedef int gboolean;
typedef char gchar;
typedef unsigned long gsize;
typedef long gssize;
typedef struct _GError GError;
typedef struct _GMarkupParseContext GMarkupParseContext;
gboolean g_file_get_contents(
  const gchar *filename,
  gchar **contents,
  gsize *length,
  GError **error);
gboolean g_markup_parse_context_parse(
  GMarkupParseContext *context,
  const gchar *text,
  gssize text_len,
  GError **error);
GMarkupParseContext *markup_context(void);
void g_print(const gchar *format, ...);
void g_free_sized(void *mem, gsize size);

// The markup parser can be fed in pieces; it is given the whole file.
static int markup(const char *name)
{
  gchar *contents;
  gsize length;
  if(!g_file_get_contents(name, &contents, &length, (GError **)0))
    return 0;
  int ok = g_markup_parse_context_parse(
    markup_context(), contents, (gssize)length, (GError **)0);
  g_free_sized(contents, length);
  return ok;
}

// The whole file printed.
static void show(const char *name)
{
  gchar *contents;
  gsize length;
  if(g_file_get_contents(name, &contents, &length, (GError **)0))
    g_print("%s", contents);
  g_free_sized(contents, length);
}

struct doc;
struct doc *doc_parse(const char *text);
const char *doc_get(const struct doc *d, const char *key);

static int summarize(const struct doc *d)
{
  return doc_get(d, "title") != NULL && doc_get(d, "author") != NULL;
}

// An opaque parser makes a document from the text.
static int document(const char *name)
{
  gchar *contents;
  gsize length;
  if(!g_file_get_contents(name, &contents, &length, (GError **)0))
    return 0;
  struct doc *d = doc_parse(contents);
  int result = summarize(d);
  g_free_sized(contents, length);
  return result;
}

struct record
{
  unsigned length;
  unsigned value;
};

// Records walked forward by their lengths.
static unsigned long records(const char *name)
{
  gchar *contents;
  gsize length;
  if(!g_file_get_contents(name, &contents, &length, (GError **)0))
    return 0;
  unsigned long total = 0;
  for(gsize offset = 0; offset + sizeof(struct record) <= length;)
  {
    const struct record *r = (const struct record *)(contents + offset);
    total += r->value;
    offset += r->length + sizeof(struct record);
  }
  g_free_sized(contents, length);
  return total;
}

int main(int argc, char **argv)
{
  if(argc < 2)
    return 1;
  show(argv[1]);
  printf("%d %d %lu\n", markup(argv[1]), document(argv[1]), records(argv[1]));
  return 0;
}
