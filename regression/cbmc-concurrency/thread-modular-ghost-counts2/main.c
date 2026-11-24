#include <assert.h>
#include <pthread.h>

pthread_mutex_t queue_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t done_lock = PTHREAD_MUTEX_INITIALIZER;
int count; // the jobs queued
int done;  // the jobs done

void *worker(void *arg)
{
  for(int k = 0; k < 2; ++k)
  {
    pthread_mutex_lock(&queue_lock);
    if(count == 0)
    {
      pthread_mutex_unlock(&queue_lock);
      continue;
    }
    count--;
    pthread_mutex_unlock(&queue_lock);
    pthread_mutex_lock(&done_lock);
    done++;
    // the three jobs may all be done
    assert(done <= 2);
    assert(done <= 3);
    pthread_mutex_unlock(&done_lock);
  }
  return 0;
}

int main()
{
  pthread_t t[2];
  for(int i = 0; i < 2; ++i)
    pthread_create(&t[i], 0, worker, 0);
  for(int i = 0; i < 3; ++i)
  {
    pthread_mutex_lock(&queue_lock);
    count++;
    pthread_mutex_unlock(&queue_lock);
  }
  return 0;
}
