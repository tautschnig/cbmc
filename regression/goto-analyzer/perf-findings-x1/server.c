#include <sys/types.h>

#include <grp.h>
#include <poll.h>
#include <pwd.h>
#include <string.h>

struct job
{
  char owner[64];
  int id;
};

struct request
{
  char username[64];
  int njobs;
  struct job **jobs;
};

static const char *system_groups[] = {"lpadmin", "sys"};
static const int num_system_groups = 2;

static int check_group(const char *user, struct passwd *pw, const char *name)
{
  struct group *group = getgrnam(name);
  if(group == 0 || pw == 0)
    return 0;
  gid_t groups[64];
  int ngroups = 64;
  getgrouplist(pw->pw_name, pw->pw_gid, groups, &ngroups);
  for(int i = 0; i < ngroups; i++)
  {
    if(groups[i] == group->gr_gid)
      return 1;
  }
  return 0;
}

// the requester's account and groups decide which attributes are private
static int private_attrs(struct request *req, const char *owner)
{
  char username[64];
  strncpy(username, req->username, sizeof(username));
  struct passwd *pw = getpwnam(username);
  if(pw != 0 && strcmp(pw->pw_name, owner) == 0)
    return 0;
  for(int i = 0; i < num_system_groups; i++)
  {
    if(check_group(username, pw, system_groups[i]))
      return 0;
  }
  return 1;
}

void copy_job(struct request *req, struct job *job, int exclude);

// one lookup of the requester and its groups per job
void get_jobs(struct request *req)
{
  for(int i = 0; i < req->njobs; i++)
  {
    struct job *job = req->jobs[i];
    int exclude = private_attrs(req, job->owner);
    copy_job(req, job, exclude);
  }
}

// the same with a cache of the requester's account for one request
struct user_cache
{
  int valid;
  struct passwd *pw;
};

static struct passwd *lookup_user(struct user_cache *cache, const char *name)
{
  if(cache->valid)
    return cache->pw;
  cache->pw = getpwnam(name);
  cache->valid = 1;
  return cache->pw;
}

void get_printers(struct request *req)
{
  struct user_cache cache = {0, 0};
  for(int i = 0; i < req->njobs; i++)
  {
    struct passwd *pw = lookup_user(&cache, req->username);
    copy_job(req, req->jobs[i], pw == 0);
  }
}

struct request *read_request(int fd);

int main(void)
{
  struct pollfd fds[1];
  for(;;)
  {
    if(poll(fds, 1, -1) < 0)
      break;
    struct request *req = read_request(fds[0].fd);
    if(req == 0)
      continue;
    if(req->njobs > 0)
      get_jobs(req);
    else
      get_printers(req);
  }
  return 0;
}
