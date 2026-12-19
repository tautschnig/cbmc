#include <stdio.h>
#include <stdlib.h>

// PostgreSQL's nodes are read as Node * (nodes.h: nodeTag): the leading
// Expr, whose first member is the NodeTag, stays first (primnodes.h's
// CoerceToDomain)
typedef enum NodeTag
{
  T_CoerceToDomain
} NodeTag;
typedef struct Node
{
  NodeTag type;
} Node;
typedef struct Expr
{
  NodeTag type;
} Expr;
typedef struct CoerceToDomain
{
  Expr xpr;
  void *arg;
  unsigned int resulttype;
  int resulttypmod;
  unsigned int resultcollid;
  int coercionformat;
  int location;
} CoerceToDomain;

// harp's filters are cast to the operation they extend (a common initial
// sequence of the type and the next pointer)
typedef struct operation
{
  int type;
  struct operation *next;
} operation;
typedef struct filter
{
  int type;
  struct operation *next;
  char eval;
  double value;
  char mode;
} filter;

// no cast: the members can move freely
typedef struct plain
{
  char flag;
  double value;
  char mode;
} plain;

void walk(Node *n);
void apply(operation *o);

CoerceToDomain domains[2000];

int main(void)
{
  char line[256];
  while(fgets(line, sizeof(line), stdin) != NULL)
  {
    CoerceToDomain *c = &domains[line[0]];
    c->xpr.type = T_CoerceToDomain;
    walk((Node *)c);
    filter *f = malloc(sizeof(filter));
    f->eval = line[0];
    apply((operation *)f);
    plain *p = malloc(sizeof(plain));
    p->flag = line[0];
    free(p);
  }
  return 0;
}
