/* FUNCTION: fegetround */

#include <fenv.h>

extern int __CPROVER_rounding_mode;

int fegetround(void)
{
__CPROVER_HIDE:;
  // CPROVER uses the x86 numbering of the rounding modes
  return
         #ifdef FE_DOWNWARD
         __CPROVER_rounding_mode==1?FE_DOWNWARD:
         #endif
         __CPROVER_rounding_mode==0?FE_TONEAREST:
         __CPROVER_rounding_mode==3?FE_TOWARDZERO:
         #ifdef FE_UPWARD
         __CPROVER_rounding_mode==2?FE_UPWARD:
         #endif
         -1;
}

/* FUNCTION: fesetround */

#include <fenv.h>

int fesetround(int rounding_mode)
{
__CPROVER_HIDE:;
  // CPROVER uses the x86 numbering of the rounding modes
  __CPROVER_rounding_mode=
    #ifdef FE_DOWNWARD
    rounding_mode==FE_DOWNWARD?1:
    #endif
    rounding_mode==FE_TONEAREST?0:
    rounding_mode==FE_TOWARDZERO?3:
    #ifdef FE_UPWARD
    rounding_mode==FE_UPWARD?2:
    #endif
    0;
  return 0; // we never fail
}

/* FUNCTION: feraiseexcept */

int feraiseexcept(int excepts)
{
__CPROVER_HIDE:;
  __CPROVER_assert(excepts == 0, "floating-point exception");
  return 0; // we never fail
}

/* FUNCTION: __dfp_set_round */

// the C front-end defines it, initialised to 0, in translation units that
// use decimal floating-point types
int __CPROVER_decimal_rounding_mode;

void __dfp_set_round(int mode)
{
__CPROVER_HIDE:;
  // libgcc's decimal floating-point support, which libdfp's fe_dec_setround
  // uses on x86 and AArch64, numbers the rounding modes as CPROVER does: 0 to
  // nearest, ties to even; 1 downward; 2 upward; 3 toward zero; 4 to nearest,
  // ties away from zero
  __CPROVER_decimal_rounding_mode = mode;
}

/* FUNCTION: __dfp_get_round */

int __CPROVER_decimal_rounding_mode;

int __dfp_get_round(void)
{
__CPROVER_HIDE:;
  return __CPROVER_decimal_rounding_mode;
}
