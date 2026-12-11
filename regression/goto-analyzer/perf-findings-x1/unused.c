#include <pwd.h>

// a library function linked into the program that main does not call
int count_users(const char **names, int n, const char *requester)
{
  int count = 0;
  for(int i = 0; i < n; i++)
  {
    struct passwd *pw = getpwnam(requester);
    count += pw != 0 && names[i][0] == pw->pw_name[0];
  }
  return count;
}

int count_used(const char **names, int n, const char *requester)
{
  int count = 0;
  for(int i = 0; i < n; i++)
  {
    struct passwd *pw = getpwnam(requester);
    count += pw != 0 && names[i][0] == pw->pw_name[0];
  }
  return count;
}

int main(int argc, const char **argv)
{
  return count_used(argv + 2, argc - 2, argv[1]);
}
