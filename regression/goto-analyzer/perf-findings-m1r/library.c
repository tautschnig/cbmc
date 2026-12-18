// A library (no main): GLib's g_file_get_contents of a path that the
// caller passes, and of a settings file in the user's configuration
// directory.
typedef int gboolean;
typedef char gchar;
typedef unsigned long gsize;
typedef struct _GError GError;
gboolean g_file_get_contents(
  const gchar *filename,
  gchar **contents,
  gsize *length,
  GError **error);
const gchar *g_get_user_config_dir(void);
gchar *g_build_filename(const gchar *first, ...);
void g_free(void *mem);

// The fields of a file that the caller names.
unsigned long count_fields(const char *path)
{
  gchar *contents;
  gsize length;
  if(!g_file_get_contents(path, &contents, &length, (GError **)0))
    return 0;
  unsigned long fields = 0;
  for(gsize i = 0; i < length; ++i)
    fields += contents[i] == ',';
  g_free(contents);
  return fields;
}

// The user's settings.
unsigned long count_settings(void)
{
  gchar *path = g_build_filename(
    g_get_user_config_dir(), "example", "settings.ini", (const gchar *)0);
  gchar *contents;
  gsize length;
  if(!g_file_get_contents(path, &contents, &length, (GError **)0))
    return 0;
  unsigned long keys = 0;
  for(gsize i = 0; i < length; ++i)
    keys += contents[i] == '=';
  g_free(contents);
  g_free(path);
  return keys;
}
