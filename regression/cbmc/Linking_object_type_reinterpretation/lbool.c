// less's screen.c
typedef enum lbool
{
  LFALSE,
  LTRUE
} lbool;

lbool term_init_done = LFALSE;

void init(void)
{
  term_init_done = 1;
}

int is_init_done(void)
{
  return term_init_done == LTRUE;
}
