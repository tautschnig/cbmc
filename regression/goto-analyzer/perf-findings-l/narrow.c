#include <stddef.h>

// PostgreSQL nodes in an AllocSet (palloc(Size)): narrowing members to
// reach the next smaller class works only with members that can give up
// bytes (F-NARROW of the L triage of the Debian broad run)
void *palloc(size_t size);
typedef unsigned int Oid;
typedef int ParseLoc;
typedef char bool;
typedef unsigned long Datum;
typedef enum NodeTag
{
  T_Const,
  T_ArrayExpr,
  T_AlterSubscriptionStmt,
  T_StackElem
} NodeTag;
typedef struct Expr
{
  NodeTag type;
} Expr;
typedef struct List List;

// primnodes.h: 40 bytes, 72 in an AllocSet; constlen as 16 bits and a
// reorder give 32 bytes (40 allocated)
typedef struct Const
{
  Expr xpr;
  Oid consttype;
  int consttypmod;
  Oid constcollid;
  int constlen;
  Datum constvalue;
  bool constisnull;
  bool constbyval;
  ParseLoc location;
} Const;

// primnodes.h: only Oids, a Boolean and ParseLocs after the Expr
typedef struct ArrayExpr
{
  Expr xpr;
  Oid array_typeid;
  Oid array_collid;
  Oid element_typeid;
  List *elements;
  bool multidims;
  ParseLoc list_start;
  ParseLoc list_end;
  ParseLoc location;
} ArrayExpr;

// parsenodes.h: the NodeTag and an enum share 8 bytes before pointers
typedef enum AlterSubscriptionType
{
  ALTER_SUBSCRIPTION_OPTIONS,
  ALTER_SUBSCRIPTION_CONNECTION
} AlterSubscriptionType;
typedef struct AlterSubscriptionStmt
{
  NodeTag type;
  AlterSubscriptionType kind;
  char *subname;
  char *conninfo;
  List *publication;
  List *options;
} AlterSubscriptionStmt;

// pgpool2's psqlscan.l: five pointers, nothing to narrow
typedef struct StackElem
{
  void *buf;
  char *bufstring;
  char *origstring;
  char *varname;
  struct StackElem *next;
} StackElem;

Const *consts;
ArrayExpr *arrays;
AlterSubscriptionStmt *stmts;
StackElem *stack;

void read_values(int n)
{
  for(int i = 0; i < n; ++i)
  {
    Const *c = palloc(sizeof(Const));
    c->constlen = 4;
    consts = c;
    ArrayExpr *a = palloc(sizeof(ArrayExpr));
    a->multidims = 0;
    arrays = a;
    AlterSubscriptionStmt *s = palloc(sizeof(AlterSubscriptionStmt));
    s->kind = ALTER_SUBSCRIPTION_OPTIONS;
    stmts = s;
    StackElem *e = palloc(sizeof(StackElem));
    e->next = stack;
    stack = e;
  }
}

int main(int argc, char **argv)
{
  read_values(argc);
  return 0;
}
