#include <stdlib.h>

// An automaton whose current state moves to a new state with each
// transition added (as libxml2's xmlAutomataNewTransition2): each call walks
// the transitions of another state.
struct state
{
  int *trans;
  int ntrans;
};

struct automaton
{
  struct state *state;
};

struct state *new_state(void);

static void add_trans(struct state *s, int t)
{
  for(int i = 0; i < s->ntrans; ++i)
    if(s->trans[i] == t)
      return;
  s->trans[s->ntrans++] = t;
}

static void generate(struct automaton *am, int t)
{
  add_trans(am->state, t);
  am->state = new_state();
}

void transition(struct automaton *am, int t)
{
  add_trans(am->state, t);
  generate(am, t);
}

// Negative: a function called by the loop's callee stores a new state.
void build(struct automaton *am, const int *t, int n)
{
  for(int i = 0; i < n; ++i)
    transition(am, t[i]);
}

// Positive control: a callee that only clears the pointer (cleanup).
static void reset_on_error(struct automaton *am, int t)
{
  if(t < 0)
    am->state = NULL;
}

void transition_same(struct automaton *am, int t)
{
  add_trans(am->state, t);
  reset_on_error(am, t);
}

void build_same(struct automaton *am, const int *t, int n)
{
  for(int i = 0; i < n; ++i)
    transition_same(am, t[i]);
}

// A writer stack created on first use (as curl's client writers): the
// growth only happens while the stack is empty.
struct writer
{
  struct writer *next;
  int phase;
};

struct transfer
{
  struct writer *stack;
};

static void writer_add(struct transfer *t, struct writer *w)
{
  struct writer **p = &t->stack;
  while(*p && (*p)->phase < w->phase)
    p = &(*p)->next;
  w->next = *p;
  *p = w;
}

static void init_stack(struct transfer *t)
{
  struct writer *w = malloc(sizeof(struct writer));
  w->phase = 0;
  writer_add(t, w);
}

void client_write(struct transfer *t)
{
  if(!t->stack)
    init_stack(t);
  for(struct writer *w = t->stack; w; w = w->next)
    w->phase++;
}

// Negative: the stack is only grown while it is empty.
void write_all(struct transfer *t, int n)
{
  for(int i = 0; i < n; ++i)
    client_write(t);
}

// A tokenizer: the cost of a call is the current token, `end - start`, not
// the offset into the input.
struct cursor
{
  const char *input;
  int n;
  int offset;
  char token[64];
};

static void copy_token(const char *z, int n, char *out)
{
  for(int i = 0; i < n; ++i)
    out[i] = z[i];
}

int next_token(struct cursor *c)
{
  while(c->offset < c->n && c->input[c->offset] == ' ')
    c->offset++;
  int start = c->offset;
  while(c->offset < c->n && c->input[c->offset] != ' ')
    c->offset++;
  if(c->offset == start)
    return 0;
  copy_token(c->input + start, c->offset - start, c->token);
  c->offset += 1;
  return 1;
}

// Negative: one token per iteration.
void tokenize(struct cursor *c)
{
  while(next_token(c))
    ;
}

// A binary tree: following `right` links (or `left` links, as to find the
// minimum of a red-black tree) is a descent bounded by the depth.
struct rbnode
{
  struct rbnode *left;
  struct rbnode *right;
  int key;
};

struct rbtree
{
  struct rbnode *root;
  struct rbnode *sentinel;
};

void timer_add(struct rbtree *t, struct rbnode *n)
{
  struct rbnode **p = &t->root;
  while(*p != NULL)
    p = &(*p)->right;
  n->right = NULL;
  *p = n;
}

// Negative: not a list walk.
void timers(struct rbtree *t, struct rbnode **n, int c)
{
  for(int i = 0; i < c; ++i)
    timer_add(t, n[i]);
}

// A copy with a body (as a fortified memcpy) that only runs when the array
// is full: amortised.
struct vec
{
  int *a;
  int n;
  int alloc;
};

static void copy_ints(int *dst, const int *src, int n)
{
  for(int i = 0; i < n; ++i)
    dst[i] = src[i];
}

void vec_push(struct vec *v, int x)
{
  if(v->n >= v->alloc)
  {
    int *old = v->a;
    v->a = malloc(sizeof(int) * v->alloc * 2);
    copy_ints(v->a, old, v->n);
    v->alloc = v->alloc * 2;
  }
  v->a[v->n++] = x;
}

// Negative: geometric growth, with the copy in a callee.
void vec_fill(struct vec *v, const int *x, int n)
{
  for(int i = 0; i < n; ++i)
    vec_push(v, x[i]);
}
