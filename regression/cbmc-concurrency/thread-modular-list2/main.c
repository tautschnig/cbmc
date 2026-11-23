#include <assert.h>
#include <pthread.h>
#include <stdlib.h>

// A job queue in the style of C-Thread-Pool: main pushes jobs at the rear
// (up to 8), the worker pulls them from the front, and runs them after the
// unlock. Main writes a job after it pushed it: a race with the worker.
struct job
{
  struct job *prev;
  void (*function)(void *);
  void *arg;
};

struct jobqueue
{
  pthread_mutex_t rwmutex;
  struct job *front;
  struct job *rear;
  int len;
};

int done;

void task(void *arg)
{
  (void)arg;
}

int push(struct jobqueue *q, struct job *newjob)
{
  pthread_mutex_lock(&q->rwmutex);
  if(q->len >= 8)
  {
    pthread_mutex_unlock(&q->rwmutex);
    return 0;
  }
  newjob->prev = NULL;
  switch(q->len)
  {
  case 0:
    q->front = newjob;
    q->rear = newjob;
    break;
  default:
    q->rear->prev = newjob;
    q->rear = newjob;
  }
  q->len++;
  pthread_mutex_unlock(&q->rwmutex);
  return 1;
}

struct job *pull(struct jobqueue *q)
{
  pthread_mutex_lock(&q->rwmutex);
  struct job *job_p = q->front;
  switch(q->len)
  {
  case 0:
    break;
  case 1:
    q->front = NULL;
    q->rear = NULL;
    q->len = 0;
    break;
  default:
    q->front = job_p->prev;
    q->len--;
  }
  pthread_mutex_unlock(&q->rwmutex);
  return job_p;
}

void *worker(void *arg)
{
  struct jobqueue *q = arg;
  for(int i = 0; i < 2; ++i)
  {
    struct job *job_p = pull(q);
    if(job_p)
    {
      void (*f)(void *) = job_p->function;
      void *a = job_p->arg;
      f(a);
      job_p->arg = 0; // (the worker's own, once it took it)
      free(job_p);
    }
  }
  return 0;
}

int main()
{
  struct jobqueue *q = malloc(sizeof(struct jobqueue));
  if(!q)
    return 0;
  pthread_mutex_init(&q->rwmutex, 0);
  q->front = NULL;
  q->rear = NULL;
  q->len = 0;
  pthread_t t;
  pthread_create(&t, 0, worker, q);
  for(int i = 0; i < 2; ++i)
  {
    struct job *newjob = malloc(sizeof(struct job));
    if(!newjob)
      return 0;
    newjob->function = task;
    newjob->arg = NULL;
    if(push(q, newjob))
      newjob->arg = q; // the worker may have taken it, or may take it now
  }
  return 0;
}
