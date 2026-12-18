// Consumers that keep the buffer, a read-all in a loop over files, a
// buffer in a global, and a validation before the pass.
#include <stdio.h>
#include <stdlib.h>

typedef int gboolean;
typedef char gchar;
typedef unsigned long gsize;
typedef long gssize;
typedef struct _GError GError;
gboolean g_file_get_contents(
  const gchar *filename,
  gchar **contents,
  gsize *length,
  GError **error);
gboolean g_utf8_validate(const gchar *str, gssize max_len, const gchar **end);
void g_print(const gchar *format, ...);
void g_free(void *mem);
typedef struct FT_LibraryRec_ *FT_Library;
typedef struct FT_FaceRec_ *FT_Face;
int FT_New_Memory_Face(
  FT_Library library,
  const unsigned char *file_base,
  long file_size,
  long face_index,
  FT_Face *aface);

// FreeType reads the font from memory for as long as the face lives.
static FT_Face font(FT_Library library, const char *name)
{
  gchar *contents;
  gsize length;
  FT_Face face = NULL;
  if(g_file_get_contents(name, &contents, &length, (GError **)0))
    FT_New_Memory_Face(
      library, (const unsigned char *)contents, (long)length, 0, &face);
  return face;
}

// Each file named on the command line, printed whole.
static void show_all(int argc, char **argv)
{
  for(int i = 1; i < argc; ++i)
  {
    gchar *contents;
    gsize length;
    if(!g_file_get_contents(argv[i], &contents, &length, (GError **)0))
      continue;
    g_print("%s", contents);
    g_free(contents);
  }
}

// The whole input in a global, for other functions.
static char *table;
static size_t table_size;

static void load_table(FILE *f)
{
  size_t capacity = 4096;
  table = malloc(capacity);
  size_t n;
  while((n = fread(table + table_size, 1, capacity - table_size, f)) > 0)
  {
    table_size += n;
    if(table_size == capacity)
      table = realloc(table, capacity *= 2);
  }
}

// Validated, then counted: two passes.
static unsigned long validated(const char *name)
{
  gchar *contents;
  gsize length;
  if(!g_file_get_contents(name, &contents, &length, (GError **)0))
    return 0;
  unsigned long lines = 0;
  if(g_utf8_validate(contents, (gssize)length, (const gchar **)0))
  {
    for(gsize i = 0; i < length; ++i)
      lines += contents[i] == '\n';
  }
  g_free(contents);
  return lines;
}

int main(int argc, char **argv)
{
  if(argc < 2)
    return 1;
  show_all(argc, argv);
  load_table(stdin);
  printf(
    "%p %lu %zu\n",
    (void *)font((FT_Library)0, argv[1]),
    validated(argv[1]),
    table_size);
  return 0;
}
