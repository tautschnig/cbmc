#include <pthread.h>

pthread_mutex_t queue_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t done_lock = PTHREAD_MUTEX_INITIALIZER;
int count; // the jobs queued
int done;  // the jobs done

void finish(void)
{
  pthread_mutex_lock(&done_lock);
  done++;
  pthread_mutex_unlock(&done_lock);
}

void *worker(void *arg)
{
  pthread_mutex_lock(&queue_lock);
  if(count == 0)
  {
    pthread_mutex_unlock(&queue_lock);
    return 0;
  }
  count--;
  pthread_mutex_unlock(&queue_lock);
  finish();
  return 0;
}

// counts a job it did not take
void *rogue(void *arg)
{
  finish();
  return 0;
}

int main()
{
  pthread_t t;
  while(1)
  {
    pthread_create(&t, 0, worker, 0);
    pthread_create(&t, 0, rogue, 0);
  }
  return 0;
}
