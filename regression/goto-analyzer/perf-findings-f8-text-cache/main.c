#include <stdlib.h>
#include <string.h>

typedef unsigned char xmlChar;
xmlChar *xmlStrncat(xmlChar *cur, const xmlChar *add, int len);

struct node
{
  struct node *children;
  struct node *last;
  xmlChar *content;
};

// libxml2's xmlTextConcat: appends by copying the text.
void text_concat(struct node *n, const xmlChar *s, int len)
{
  n->content = xmlStrncat(n->content, s, len);
}

// The parser context of libxml2: the cache of the last text node.
struct parser
{
  struct node *node;
  int nodelen;
  int nodemem;
};

// libxml2's xmlSAX2Text: appends in place while nodemem != 0, otherwise
// copies and re-establishes the cache.
void sax_text(struct parser *ctxt, const xmlChar *s, int len)
{
  struct node *last = ctxt->node->last;
  if(last == NULL)
    return;
  if(ctxt->nodemem != 0)
  {
    if(ctxt->nodelen + len >= ctxt->nodemem)
    {
      ctxt->nodemem = 2 * (ctxt->nodemem + len);
      last->content = realloc(last->content, ctxt->nodemem);
    }
    memcpy(last->content + ctxt->nodelen, s, len);
    ctxt->nodelen += len;
    last->content[ctxt->nodelen] = 0;
  }
  else
  {
    text_concat(last, s, len);
    ctxt->nodelen = (int)strlen((char *)last->content);
    ctxt->nodemem = ctxt->nodelen + 1;
  }
}

// libxml2's xmlParseReference before 2.13: resets the cache, so the next
// text appended to the same node is copied.
void parse_reference(struct parser *ctxt)
{
  ctxt->nodemem = 0;
  ctxt->nodelen = 0;
}

// A new element: the text appended next is another node.
void start_element(struct parser *ctxt, struct node *n)
{
  ctxt->node = n;
  ctxt->nodemem = 0;
}

// A value for which the append does not copy.
void end_element(struct parser *ctxt)
{
  ctxt->nodemem = -1;
}

// The transformation context of libxslt: the output's insertion point and
// the cache of the last text.
struct xform
{
  struct node *insert;
  const xmlChar *lasttext;
  int lasttuse;
  int lasttsize;
};

// libxslt's xsltAddTextString: appends in place while lasttext is the
// target's content.
struct node *
add_text(struct xform *ctxt, struct node *target, const xmlChar *s, int len)
{
  if(ctxt->lasttext == target->content)
  {
    if(ctxt->lasttuse + len + 1 > ctxt->lasttsize)
    {
      ctxt->lasttsize = 2 * (ctxt->lasttuse + len + 1);
      target->content = realloc(target->content, ctxt->lasttsize);
      ctxt->lasttext = target->content;
    }
    memcpy(target->content + ctxt->lasttuse, s, len);
    ctxt->lasttuse += len;
    target->content[ctxt->lasttuse] = 0;
  }
  else
  {
    text_concat(target, s, len);
    ctxt->lasttext = target->content;
    ctxt->lasttuse = (int)strlen((char *)target->content);
    ctxt->lasttsize = ctxt->lasttuse;
  }
  return target;
}

// The output of a sequence of instructions (xsltApplyOneTemplate).
void apply(struct xform *ctxt, const xmlChar *s)
{
  if(ctxt->insert->last != NULL)
    add_text(ctxt, ctxt->insert->last, s, (int)strlen((const char *)s));
}

struct node *new_node(void)
{
  return calloc(1, sizeof(struct node));
}

void add_child(struct node *parent, struct node *child)
{
  parent->last = child;
}

// libxslt's xsltEvalTemplateString before 4ccc06b: the output goes to a
// temporary node; ctxt->insert is restored, ctxt->lasttext is not.
xmlChar *eval_string(struct xform *ctxt, const xmlChar *s)
{
  struct node *fake = new_node();
  struct node *old = ctxt->insert;
  ctxt->insert = fake;
  apply(ctxt, s);
  ctxt->insert = old;
  return fake->last != NULL ? fake->last->content : NULL;
}

// After the fix: the cache is saved and restored too.
xmlChar *eval_string_fixed(struct xform *ctxt, const xmlChar *s)
{
  struct node *fake = new_node();
  struct node *old = ctxt->insert;
  const xmlChar *old_text = ctxt->lasttext;
  int old_use = ctxt->lasttuse;
  int old_size = ctxt->lasttsize;
  ctxt->insert = fake;
  apply(ctxt, s);
  ctxt->insert = old;
  ctxt->lasttext = old_text;
  ctxt->lasttuse = old_use;
  ctxt->lasttsize = old_size;
  return fake->last != NULL ? fake->last->content : NULL;
}

// The output goes into a new child of the old insertion point: the text
// appended after it is another node.
void copy_element(struct xform *ctxt, const xmlChar *s)
{
  struct node *old = ctxt->insert;
  struct node *child = new_node();
  add_child(old, child);
  ctxt->insert = child;
  apply(ctxt, s);
  ctxt->insert = old;
}

struct document
{
  struct node *children;
};

struct document *new_document(struct xform *ctxt);

// libxslt's xsltEvalVariable before 774765a: the output goes to a result
// tree fragment (a document, cast to a node).
struct document *eval_variable(struct xform *ctxt, const xmlChar *s)
{
  struct node *old = NULL;
  struct document *container = new_document(ctxt);
  old = ctxt->insert;
  ctxt->insert = (struct node *)container;
  apply(ctxt, s);
  ctxt->insert = old;
  return container;
}
