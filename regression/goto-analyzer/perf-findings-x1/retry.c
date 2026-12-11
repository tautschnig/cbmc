#include <sys/types.h>

#include <errno.h>
#include <pwd.h>
#include <stdlib.h>

// retries on EINTR: the loop is not per item
struct passwd *xgetpwnam(const char *name)
{
  struct passwd *pw;
  do
  {
    errno = 0;
    pw = getpwnam(name);
  } while(pw == 0 && errno == EINTR);
  return pw;
}

// grows the buffer on ERANGE: the loop is not per item
int lookup_uid(const char *name, uid_t *uid)
{
  size_t length = 1024;
  char *buffer = malloc(length);
  struct passwd pwd, *result = 0;
  int r;
  for(;;)
  {
    r = getpwnam_r(name, &pwd, buffer, length, &result);
    if(r != ERANGE)
      break;
    length *= 2;
    buffer = realloc(buffer, length);
  }
  if(r == 0 && result != 0)
    *uid = pwd.pw_uid;
  free(buffer);
  return r;
}

// a loop over the names: one lookup per name
int count_users(const char **names, int n)
{
  int count = 0;
  for(int i = 0; i < n; i++)
  {
    if(xgetpwnam(names[i]) != 0)
      count++;
  }
  return count;
}
