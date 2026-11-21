#include <stddef.h>

char *strcat(char *dest, const char *src);
char *strcpy(char *dest, const char *src);
size_t strlen(const char *s);
int sprintf(char *str, const char *format, ...);
void *realloc(void *p, size_t size);
void *malloc(size_t size);
typedef unsigned char xmlChar;
xmlChar *xmlStrcat(xmlChar *cur, const xmlChar *add);
int puts(const char *s);

// Positive: strcat into the same buffer.
void join(char *buffer, char **parts, int n)
{
  buffer[0] = 0;
  for(int i = 0; i < n; i++)
    strcat(buffer, parts[i]);
}

// Negative: the buffer is reset in every iteration.
void reset(char *buffer, char **parts, int n)
{
  for(int i = 0; i < n; i++)
  {
    buffer[0] = 0;
    strcat(buffer, parts[i]);
    puts(buffer);
  }
}

// Negative: a different buffer in every iteration.
void different(char **buffers, char **parts, int n)
{
  for(int i = 0; i < n; i++)
    strcat(buffers[i], parts[i]);
}

// Positive: the result is assigned back.
xmlChar *join_xml(xmlChar **parts, int n)
{
  xmlChar *result = 0;
  for(int i = 0; i < n; i++)
    result = xmlStrcat(result, parts[i]);
  return result;
}

// Positive: strcpy to the end found by strlen.
void end_pointer(char *buffer, char **parts, int n)
{
  for(int i = 0; i < n; i++)
    strcpy(buffer + strlen(buffer), parts[i]);
}

// Positive: printing a buffer onto itself.
void self_print(char *buffer, char **parts, int n)
{
  for(int i = 0; i < n; i++)
    sprintf(buffer, "%s%s", buffer, parts[i]);
}

// Positive: the block grows by one element per reallocation.
int *grow_by_one(int n)
{
  int *p = 0;
  size_t count = 0;
  for(int i = 0; i < n; i++)
  {
    int *q = realloc(p, (count + 1) * sizeof(int));
    if(!q)
      return p;
    p = q;
    p[count++] = i;
  }
  return p;
}

// Negative: geometric growth.
char *grow_geometrically(int n)
{
  char *p = 0;
  size_t length = 0, capacity = 0;
  for(int i = 0; i < n; i++)
  {
    if(length == capacity)
    {
      capacity = capacity ? 2 * capacity : 16;
      p = realloc(p, capacity);
    }
    p[length++] = 'a';
  }
  return p;
}

// Negative: the block is not carried over to the next iteration.
void fresh_each_time(int n)
{
  for(int i = 0; i < n; i++)
  {
    char *p = malloc(10);
    p = realloc(p, 20);
    puts(p);
  }
}

int main(void)
{
  return 0;
}

// Positive: an append function (body available) that walks to the end.
struct item
{
  int value;
  struct item *next;
};

struct item *append(struct item *list, int value)
{
  struct item *new_item = malloc(sizeof(struct item));
  new_item->value = value;
  new_item->next = 0;
  if(!list)
    return new_item;
  struct item *last = list;
  while(last->next)
    last = last->next;
  last->next = new_item;
  return list;
}

struct item *build(int n)
{
  struct item *list = 0;
  for(int i = 0; i < n; i++)
    list = append(list, i);
  return list;
}

// Negative: the capacity is recomputed as twice the count.
int *grow_double_count(int n)
{
  int *p = 0;
  size_t count = 0, capacity = 0;
  for(int i = 0; i < n; i++)
  {
    if(count == capacity)
    {
      capacity = count * 2 + 16;
      p = realloc(p, capacity * sizeof(int));
    }
    p[count++] = i;
  }
  return p;
}

// Negative: the append function returns the new end, which the loop keeps.
char *append_at_end(char *dst, const char *src)
{
  while(*dst)
    dst++;
  while((*(dst++) = *(src++)))
    ;
  return --dst;
}

void keep_end(char *buffer, char **parts, int n)
{
  char *end = buffer;
  for(int i = 0; i < n; i++)
    end = append_at_end(end, parts[i]);
}

// Negative: find_next resumes after the previous match; the loop advances.
struct item *find_next(struct item *from, int value)
{
  while(from && from->value != value)
    from = from->next;
  return from;
}

int count_value(struct item *list, int value)
{
  int n = 0;
  struct item *p = list;
  while((p = find_next(p, value)) != 0)
  {
    n++;
    p = p->next;
  }
  return n;
}
