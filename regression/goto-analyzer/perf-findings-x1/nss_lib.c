#include <grp.h>
#include <pwd.h>
#include <string.h>

// looks up the user and the group on every call
int user_in_group(const char *user, const char *group)
{
  struct group *g = getgrnam(group);
  if(g == NULL)
    return 0;
  for(char **member = g->gr_mem; *member != NULL; ++member)
  {
    if(strcmp(*member, user) == 0)
      return 1;
  }
  struct passwd *pw = getpwnam(user);
  return pw != NULL && pw->pw_gid == g->gr_gid;
}
