#include <string.h>

// F6 reports a search only if the items are compared with a key that varies
// with the outer loop (breadth triage B, "const-compare").
enum kind
{
  LEAF,
  GRID
};

struct cell
{
  enum kind type;
  const char *name;
  int value;
};

// Negative: the items are compared with an enumeration constant (a type
// dispatch, as newt's shuffleGrid).
int count_grids(struct cell **rows, int n, int cols)
{
  int c = 0;
  for(int i = 0; i < n; i++)
    for(int j = 0; j < cols; j++)
      if(rows[i][j].type == GRID)
      {
        c++;
        break;
      }
  return c;
}

// Negative: the items are compared with NULL (an existence test, as
// openldap's asyncmeta_db_has_mscs).
int any_null(const char ***table, int n, int m)
{
  for(int i = 0; i < n; i++)
    for(int j = 0; j < m; j++)
      if(table[i][j] == 0)
        return 1;
  return 0;
}

// Negative: the items are compared with a value that is the same in every
// iteration (libavif's avifImageIsOpaque).
int is_opaque(const int *plane, int rows, int cols, int opaque)
{
  for(int i = 0; i < rows; i++)
    for(int j = 0; j < cols; j++)
      if(plane[i * cols + j] != opaque)
        return 0;
  return 1;
}

// Negative: arithmetic on the counters is compared with a constant
// (gdk-pixbuf's checkerboard).
void checker(int *pixels, int rows, int cols)
{
  for(int i = 0; i < rows; i++)
    for(int j = 0; j < cols; j++)
      if((i + j) % 2 == 0)
        pixels[i * cols + j] = 0;
}

// Negative: a string comparison with a constant name (a filter).
int count_named(struct cell **rows, int n, int m)
{
  int c = 0;
  for(int i = 0; i < n; i++)
    for(int j = 0; j < m; j++)
      if(strcmp(rows[i][j].name, "x") == 0)
      {
        c++;
        break;
      }
  return c;
}

// Positive: a string comparison with a key of the outer iteration.
int count_known(const char **keys, int n, struct cell *cells, int m)
{
  int c = 0;
  for(int i = 0; i < n; i++)
    for(int j = 0; j < m; j++)
      if(strcmp(cells[j].name, keys[i]) == 0)
      {
        c++;
        break;
      }
  return c;
}

int match(const struct cell *a, const int *v);

// Positive: a comparison callee is passed an item and the key (`if(match(
// &a[j], &v[i]))`, which goto-cc writes as `!= 0`).
int count_matching(const int *values, int n, struct cell *cells, int m)
{
  int c = 0;
  for(int i = 0; i < n; i++)
    for(int j = 0; j < m; j++)
      if(match(&cells[j], &values[i]))
      {
        c++;
        break;
      }
  return c;
}

// Positive: a type check precedes the key comparison (lvm2's
// create_dev_types); all comparisons of the inner loop are considered.
int find_values(const int *values, int n, struct cell *cells, int m)
{
  int c = 0;
  for(int i = 0; i < n; i++)
    for(int j = 0; j < m; j++)
    {
      if(cells[j].type != LEAF)
        continue;
      if(cells[j].value == values[i])
      {
        c++;
        break;
      }
    }
  return c;
}

char *read_line(char *buf, int size);

// Positive: the key is the contents of a buffer that the outer loop refills
// (cups' recv_print_job: `strcmp(data[i], line + 1)`).
int find_lines(char **data, int num)
{
  char line[256];
  int found = 0;
  while(read_line(line, sizeof(line)))
  {
    int i;
    for(i = 0; i < num; i++)
      if(!strcmp(data[i], line + 1))
        break;
    if(i < num)
      found++;
  }
  return found;
}

int in_scope(const struct cell *cell, const unsigned long *value);

// Positive: the key is a local variable whose address is passed (libX11's
// `ismatch_scopes(&fontdata[i], &value, False)`).
int scopes(struct cell *cells, int m, const unsigned char *c, int len)
{
  int found = 0;
  unsigned long value;
  for(; len; len--)
  {
    value = *c++;
    for(int i = 0; i < m; i++)
      if(in_scope(&cells[i], &value))
      {
        found++;
        break;
      }
  }
  return found;
}

int first_column(int c);
int combining(int c);
int in_row(int c, int row);

// Positive: the key is set by an enclosing loop (libidn's pr29_4).
int problem(const int *in, int len)
{
  int row;
  for(int i = 0; i < len; i++)
    if((row = first_column(in[i])) > 0)
      for(int j = i + 1; j < len; j++)
        if(combining(in[j]))
          for(int k = j + 1; k < len; k++)
            if(in_row(in[k], row))
              return 1;
  return 0;
}

int main(void)
{
  return 0;
}
