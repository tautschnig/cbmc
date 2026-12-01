#include <stdlib.h>

// Scope-based freeing in the style of the Linux kernel's
// include/linux/cleanup.h (v7.4): __free(), no_free_ptr(), return_ptr() and
// retain_and_null_ptr()

#define __cleanup(func) __attribute__((__cleanup__(func)))

#define DEFINE_FREE(_name, _type, _free)                                       \
  static inline void __free_##_name(void *p)                                   \
  {                                                                            \
    _type _T = *(_type *)p;                                                    \
    _free;                                                                     \
  }

#define __free(_name) __cleanup(__free_##_name)

#define __get_and_null(p, nullvalue)                                           \
  ({                                                                           \
    __auto_type __ptr = &(p);                                                  \
    __auto_type __val = *__ptr;                                                \
    *__ptr = nullvalue;                                                        \
    __val;                                                                     \
  })

#define no_free_ptr(p) ((typeof(p))__get_and_null(p, NULL))
#define return_ptr(p) return no_free_ptr(p)
#define retain_and_null_ptr(p) ((void)__get_and_null(p, NULL))

static void kfree(const void *p)
{
  free((void *)p);
}

DEFINE_FREE(kfree, void *, if(_T) kfree(_T))

struct foo
{
  int a;
  struct foo *next;
};

static struct foo *registered;

static struct foo *make(int fail)
{
  struct foo *f __free(kfree) = malloc(sizeof(*f));
  if(!f)
    return NULL;
  if(fail == 1)
    return NULL; // f is freed here
  f->a = fail;
  return_ptr(f); // the caller owns f
}

static int register_foo(struct foo *f)
{
  if(registered)
    return -1;
  registered = f;
  return 0;
}

static int use(int fail)
{
  char *buffer __free(kfree) = malloc(16);
  if(!buffer)
    return -1;

  struct foo *f __free(kfree) = make(fail);
  if(!f)
    return -2; // buffer is freed here

  buffer[0] = (char)f->a;
  if(fail == 2)
    return -3; // f and buffer are freed here

#ifdef LEAK
  retain_and_null_ptr(f); // nobody owns f
#else
  if(register_foo(f) == 0)
    retain_and_null_ptr(f); // registered owns f
#endif
  return 0;
}

int main(void)
{
  int fail;
  use(fail);
  use(fail);
  free(registered);
  return 0;
}
