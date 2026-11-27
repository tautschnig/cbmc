#include <stddef.h>

size_t strlen(const char *s);
char *strchr(const char *s, int c);
int putchar(int c);
void unknown_function(void);

// Positive: s is not written in the loop.
int count_x(const char *s)
{
  int n = 0;
  for(size_t i = 0; i < strlen(s); i++)
    if(s[i] == 'x')
      n++;
  return n;
}

// Positive: putchar does not write memory of the caller.
void print_all(const char *s)
{
  for(size_t i = 0; i < strlen(s); i++)
    putchar(s[i]);
}

// Positive, but only if the unknown function does not modify s.
void with_unknown_call(const char *s)
{
  for(size_t i = 0; i < strlen(s); i++)
    unknown_function();
}

// Positive: writes go to a local buffer that s cannot point to.
void copy_local(const char *s)
{
  char buffer[100];
  for(size_t i = 0; i < strlen(s); i++)
    buffer[i % 100] = s[i];
  putchar(buffer[0]);
}

// Positive: a user function that is a traversal of its argument.
size_t my_length(const char *s)
{
  size_t n = 0;
  while(s[n])
    n++;
  return n;
}

int user_traversal(const char *s, const char *t)
{
  int k = 0;
  for(size_t i = 0; i < my_length(s); i++)
    k += t[i];
  return k;
}

// Positive: the set is scanned in every iteration (an index would do).
int search_set(const char *set, const char *in)
{
  int k = 0;
  for(int i = 0; in[i]; i++)
    if(strchr(set, in[i]))
      k++;
  return k;
}

// Negative: the set is a short literal.
int search_literal(const char *in)
{
  int k = 0;
  for(int i = 0; in[i]; i++)
    if(strchr(" \t", in[i]))
      k++;
  return k;
}

// Negative: t may point into the same object as s.
void may_alias(const char *s, char *t)
{
  for(size_t i = 0; i < strlen(s); i++)
    t[i] = 'a';
}

// Negative: the traversed string differs in every iteration.
size_t suffixes(const char *s, size_t n)
{
  size_t total = 0;
  for(size_t i = 0; i < n; i++)
    total += strlen(s + i);
  return total;
}

// Negative: not executed in every iteration.
size_t conditional(const char *s, int *a, int n)
{
  size_t total = 0;
  for(int i = 0; i < n; i++)
    if(a[i] == 42)
      total += strlen(s);
  return total;
}

// Negative: s is assigned in the loop.
size_t reassigned(const char **strings, int n)
{
  size_t total = 0;
  const char *s = strings[0];
  for(int i = 0; i < n; i++)
  {
    total += strlen(s);
    s = strings[i];
  }
  return total;
}

int main(void)
{
  return 0;
}

// Negative: q comes from a call and may point anywhere, including into s.
char *get_buffer(void);
void from_call(const char *s)
{
  char *q = get_buffer();
  for(size_t i = 0; i < strlen(s); i++)
    q[i] = 'a';
}

// Negative: a user-defined comparison stops at the first difference; it is
// only redundant if both arguments are invariant.
int my_compare(const char *a, const char *b)
{
  while(*a && *a == *b)
  {
    a++;
    b++;
  }
  return *a - *b;
}

struct node
{
  const char *name;
  struct node *next;
};

int count_matches(struct node *list, const char *key)
{
  int n = 0;
  for(; list; list = list->next)
    if(my_compare(key, list->name) == 0)
      n++;
  return n;
}

// Negative: `do { ... } while(0)` from a macro is not a loop.
void report(void);
#define CHECK(c)                                                               \
  do                                                                           \
  {                                                                            \
    if(!(c))                                                                   \
      report();                                                                \
  } while(0)

void macro_loop(const char *s)
{
  CHECK(strchr(s, 'x'));
}

// Negative: the sets are short and constant.
static const char separators[] = " \t,;";
static const char *quotes = "\"'`";

int count_special(const char *in)
{
  int k = 0;
  for(int i = 0; in[i]; i++)
    if(strchr(separators, in[i]))
      k++;
  for(int i = 0; in[i]; i++)
    if(strchr(quotes, in[i]))
      k++;
  return k;
}

// Negative: the callee is passed the address of the pointer and changes it.
int next_key(void *iterator, const char **key);

size_t total_key_length(void *iterator)
{
  size_t total = 0;
  const char *key;
  while(next_key(iterator, &key))
    total += strlen(key);
  return total;
}

// Negative: fgets writes the local buffer that the comparison reads.
char *fgets(char *s, int size, void *stream);
int strncmp(const char *a, const char *b, size_t n);

int skip_to_section(void *stream)
{
  char buf[128];
  while(fgets(buf, sizeof(buf), stream))
  {
    if(strncmp("Section:\n", buf, sizeof(buf)) == 0)
      return 1;
  }
  return 0;
}
