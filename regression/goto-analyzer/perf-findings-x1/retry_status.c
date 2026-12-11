#include <sys/types.h>

#include <pwd.h>
#include <string.h>

struct connection
{
  int fd;
  char auth[256];
};

int http_post(struct connection *c, const char *resource);
int http_update(struct connection *c);
int http_reconnect(struct connection *c);

static const char *current_user = "lp";

// cupsDoAuthentication: the password entry of the current user
static int do_authentication(struct connection *c)
{
  struct passwd pw, *result = 0;
  char buffer[1024];
  getpwnam_r(current_user, &pw, buffer, sizeof(buffer), &result);
  if(result == 0)
    return -1;
  strncpy(c->auth, result->pw_name, sizeof(c->auth) - 1);
  return 0;
}

// cupsSendRequest: the request is repeated only after the server answered
// 401 and the client authenticated
int send_request(struct connection *c, const char *resource)
{
  for(;;)
  {
    int status = http_post(c, resource);
    switch(status)
    {
    case 100:
    case 200:
      return status;
    case 401:
      if(do_authentication(c))
        return -1;
      if(http_reconnect(c))
        return -1;
      break;
    default:
      return status;
    }
  }
}

// cupsGetFd: the same with an if and continue
int get_file(struct connection *c, const char *resource)
{
  int status;
  do
  {
    status = http_update(c);
    if(status == 401)
    {
      if(do_authentication(c))
        break;
      continue;
    }
  } while(status == 100);
  return status;
}

// _ppdCreateFromIPP2: one request per language
void get_strings(struct connection *c, const char **languages, int n)
{
  for(int i = 0; i < n; i++)
    send_request(c, languages[i]);
}

// the same lookup for another client
static int do_login(struct connection *c)
{
  struct passwd pw, *result = 0;
  char buffer[1024];
  getpwnam_r(current_user, &pw, buffer, sizeof(buffer), &result);
  return result == 0 ? -1 : 0;
}

// cupsGetResponse: logs in when the server answered 401, and its caller
// repeats the request
static int get_response(struct connection *c)
{
  int status = http_update(c);
  if(status == 401)
  {
    if(!do_login(c))
      http_reconnect(c);
    return 0;
  }
  return 1;
}

// cupsDoIORequest
static int do_request(struct connection *c, const char *resource)
{
  int response = 0;
  while(response == 0)
  {
    if(http_post(c, resource) < 0)
      return -1;
    response = get_response(c);
  }
  return response;
}

// one request per item
void get_all(struct connection *c, const char **resources, int n)
{
  for(int i = 0; i < n; i++)
    do_request(c, resources[i]);
}

struct statement;
int step(struct statement *s);

// a loop over rows: the status selects the rows, nothing is retried, and
// the account is looked up per row
int count_rows(struct statement *s)
{
  int count = 0;
  int rc;
  while((rc = step(s)) == 100)
  {
    if(getpwnam("daemon") != 0)
      count++;
  }
  return count;
}
