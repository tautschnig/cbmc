#include <stdio.h>
#include <stdlib.h>

void write_deal(const char *file, int deal);
int read_result(const char *file);

// dealer's dd(): an external solver on files that it writes
static int solve(int deal)
{
  char cmd[256];
  write_deal("in.txt", deal);
  sprintf(cmd, "bridge -d -q %s >%s", "in.txt", "out.txt");
  system(cmd);
  return read_result("out.txt");
}

// one solver process per deal
int analyse(int deals)
{
  int tricks = 0;
  for(int d = 0; d < deals; d++)
    tricks += solve(d);
  return tricks;
}

// xscreensaver-systemd: a command per event (an action, not a query)
static void lock_cb(void)
{
  system("xscreensaver-command -lock");
}

void (*on_lock)(void) = lock_cb;

// the kernel release does not change while the program runs: cacheable
int count_matching(const char **names, int n)
{
  int count = 0;
  for(int i = 0; i < n; i++)
  {
    char release[64];
    FILE *f = popen("uname -r", "r");
    if(f == 0)
      continue;
    if(fgets(release, sizeof(release), f) != 0 && release[0] == names[i][0])
      count++;
    pclose(f);
  }
  return count;
}
