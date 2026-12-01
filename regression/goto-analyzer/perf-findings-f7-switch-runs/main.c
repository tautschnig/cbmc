#include <stdlib.h>

// F7 in loops that switch the collection only on some paths: a parser's
// current element, set by one kind of token, while another kind of token
// adds to it (expat's doProlog and defineAttribute).
struct att_decl
{
  void *id;
};

struct element_type
{
  int n;
  int alloc;
  struct att_decl *atts;
};

struct parser
{
  struct element_type *decl;
  const int *tokens;
  int pos;
  struct element_type *types;
  void **ids;
};

static int next_token(struct parser *p)
{
  return p->tokens[p->pos++];
}

static struct element_type *element_named(struct parser *p)
{
  return &p->types[p->tokens[p->pos++]];
}

static void *attribute_id(struct parser *p)
{
  return p->ids[p->tokens[p->pos++]];
}

static int define_attribute(struct element_type *t, void *id)
{
  for(int i = 0; i < t->n; i++)
    if(t->atts[i].id == id)
      return 1;
  if(t->n == t->alloc)
  {
    t->alloc = t->alloc ? 2 * t->alloc : 8;
    t->atts = realloc(t->atts, t->alloc * sizeof *t->atts);
    if(!t->atts)
      return 0;
  }
  t->atts[t->n].id = id;
  t->n++;
  return 1;
}

// Positive: runs of attribute tokens add to the same element.
void prolog(struct parser *p)
{
  int tok;
  while((tok = next_token(p)) != 0)
  {
    switch(tok)
    {
    case 1:
      p->decl = element_named(p);
      break;
    case 2:
      define_attribute(p->decl, attribute_id(p));
      break;
    }
  }
}

void declaration(struct parser *p);

// Positive: a call with unknown effects that is passed the parser, on the
// path of another token (expat's processXmlDecl), is avoided as well.
void prolog_decl(struct parser *p)
{
  int tok;
  while((tok = next_token(p)) != 0)
  {
    switch(tok)
    {
    case 1:
      p->decl = element_named(p);
      break;
    case 2:
      define_attribute(p->decl, attribute_id(p));
      break;
    case 3:
      declaration(p);
      break;
    }
  }
}

// Negative: another token resets the attributes of the current element,
// which limits the runs.
void prolog_reset(struct parser *p)
{
  int tok;
  while((tok = next_token(p)) != 0)
  {
    switch(tok)
    {
    case 1:
      p->decl = element_named(p);
      break;
    case 2:
      define_attribute(p->decl, attribute_id(p));
      break;
    case 3:
      p->decl->n = 0;
      break;
    }
  }
}

// Negative: every iteration that adds also switches the element first.
void prolog_each(struct parser *p)
{
  while(next_token(p))
  {
    p->decl = element_named(p);
    define_attribute(p->decl, attribute_id(p));
  }
}

int main(void)
{
  return 0;
}
