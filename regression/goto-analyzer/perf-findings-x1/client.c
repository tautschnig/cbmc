#include <stdio.h>

int user_in_group(const char *user, const char *group);

// the requester's membership is checked again for every file
void list_files(const char **files, int n, const char *requester)
{
  for(int i = 0; i < n; i++)
  {
    if(user_in_group(requester, "admin"))
      printf("%s\n", files[i]);
  }
}
