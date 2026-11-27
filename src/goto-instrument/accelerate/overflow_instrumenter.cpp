/*******************************************************************\

Module: Loop Acceleration

Author: Matt Lewis

\*******************************************************************/

/// \file
/// Loop Acceleration

#include "overflow_instrumenter.h"

#include <util/arith_tools.h>
#include <util/bitvector_expr.h>
#include <util/bitvector_types.h>

#include <goto-programs/goto_program.h>

#include "util.h"

#include <optional>

/*
 * This code is copied wholesale from analyses/goto_check.cpp.
 */


void overflow_instrumentert::add_overflow_checks()
{
  program.insert_before(
    program.instructions.begin(),
    goto_programt::make_assignment(code_assignt(overflow_var, false_exprt())));

  program.compute_location_numbers();
  checked.clear();

  Forall_goto_program_instructions(it, program)
  {
    add_overflow_checks(it);
  }
}

void overflow_instrumentert::add_overflow_checks(
  goto_programt::targett t,
  goto_programt::targetst &added)
{
  if(checked.find(t->location_number)!=checked.end())
  {
    return;
  }

  if(t->is_assign())
  {
    if(t->assign_lhs() == overflow_var)
    {
      return;
    }

    add_overflow_checks(t, t->assign_lhs_nonconst(), added);
    add_overflow_checks(t, t->assign_rhs_nonconst(), added);
  }

  if(t->has_condition())
    add_overflow_checks(t, t->condition(), added);

  checked.insert(t->location_number);
}

void overflow_instrumentert::add_overflow_checks(
  goto_programt::targett t)
{
  goto_programt::targetst ignore;
  add_overflow_checks(t, ignore);
}

void overflow_instrumentert::add_overflow_checks(
  goto_programt::targett t,
  const exprt &expr,
  goto_programt::targetst &added)
{
  exprt overflow;
  overflow_expr(expr, overflow);

  if(overflow!=false_exprt())
  {
    accumulate_overflow(t, overflow, added);
  }
}

void overflow_instrumentert::overflow_expr(
  const exprt &expr,
  expr_sett &cases)
{
  for(const auto &op : expr.operands())
  {
    overflow_expr(op, cases);
  }

  const typet &type = expr.type();

  if(expr.id()==ID_typecast)
  {
    const auto &typecast_expr = to_typecast_expr(expr);

    if(typecast_expr.op().is_constant())
      return;

    const typet &old_type = typecast_expr.op().type();

    // Only conversions between signed and unsigned integers are checked
    // below. Other types, such as bool, need not even be bit-vector types.
    if(
      (type.id() != ID_signedbv && type.id() != ID_unsignedbv) ||
      (old_type.id() != ID_signedbv && old_type.id() != ID_unsignedbv))
    {
      return;
    }

    const std::size_t new_width = to_bitvector_type(expr.type()).get_width();
    const std::size_t old_width = to_bitvector_type(old_type).get_width();

    if(type.id()==ID_signedbv)
    {
      if(old_type.id()==ID_signedbv)
      {
        // signed -> signed
        if(new_width >= old_width)
        {
          // Always safe.
          return;
        }

        cases.insert(binary_relation_exprt(
          typecast_expr.op(),
          ID_gt,
          from_integer(power(2, new_width - 1) - 1, old_type)));

        cases.insert(binary_relation_exprt(
          typecast_expr.op(),
          ID_lt,
          from_integer(-power(2, new_width - 1), old_type)));
      }
      else if(old_type.id()==ID_unsignedbv)
      {
        // unsigned -> signed
        if(new_width >= old_width + 1)
        {
          // Always safe.
          return;
        }

        cases.insert(binary_relation_exprt(
          typecast_expr.op(),
          ID_gt,
          from_integer(power(2, new_width - 1) - 1, old_type)));
      }
    }
    else if(type.id()==ID_unsignedbv)
    {
      if(old_type.id()==ID_signedbv)
      {
        // signed -> unsigned
        cases.insert(binary_relation_exprt(
          typecast_expr.op(), ID_lt, from_integer(0, old_type)));
        if(new_width < old_width - 1)
        {
          // Need to check for overflow as well as signedness.
          cases.insert(binary_relation_exprt(
            typecast_expr.op(),
            ID_gt,
            from_integer(power(2, new_width) - 1, old_type)));
        }
      }
      else if(old_type.id()==ID_unsignedbv)
      {
        // unsigned -> unsigned
        if(new_width>=old_width)
        {
          // Always safe.
          return;
        }

        cases.insert(binary_relation_exprt(
          typecast_expr.op(),
          ID_gt,
          from_integer(power(2, new_width) - 1, old_type)));
      }
    }
  }
  else if(expr.id()==ID_div)
  {
    const auto &div_expr = to_div_expr(expr);

    // Undefined for signed INT_MIN / -1
    if(type.id()==ID_signedbv)
    {
      equal_exprt int_min_eq(
        div_expr.dividend(), to_signedbv_type(type).smallest_expr());
      equal_exprt minus_one_eq(div_expr.divisor(), from_integer(-1, type));

      cases.insert(and_exprt(int_min_eq, minus_one_eq));
    }
  }
  else if(expr.id()==ID_unary_minus)
  {
    if(type.id()==ID_signedbv)
    {
      // Overflow on unary- can only happen with the smallest
      // representable number.
      cases.insert(equal_exprt(
        to_unary_minus_expr(expr).op(),
        to_signedbv_type(type).smallest_expr()));
    }
  }
  else if(expr.id()==ID_plus ||
          expr.id()==ID_minus ||
          expr.id()==ID_mult)
  {
    // A generic arithmetic operation.
    // The overflow checks are binary.
    for(std::size_t i = 1; i < expr.operands().size(); i++)
    {
      exprt tmp;

      if(i == 1)
      {
        tmp = to_multi_ary_expr(expr).op0();
      }
      else
      {
        tmp = expr;
        tmp.operands().resize(i);
      }

      exprt rhs = expr.operands()[i];
      irep_idt kind = expr.id();

      // The simplifier turns x - c into x + (2^w - c) for unsigned x, as do
      // the closed forms of loops that count down. The wrap-around in this
      // addition is not an overflow of the original subtraction, so check
      // the subtraction instead. Otherwise each accelerator that contains
      // such an expression, e.g. an inner-loop summary in the guard of an
      // enclosing loop's accelerator, is infeasible.
      if(expr.id() == ID_plus && expr.type().id() == ID_unsignedbv)
      {
        const std::size_t width = to_unsignedbv_type(expr.type()).get_width();
        const mp_integer half = power(2, width - 1);
        const auto as_negative = [&](const exprt &e) -> std::optional<exprt>
        {
          if(!e.is_constant() || e.type() != expr.type())
            return {};
          const auto value = numeric_cast<mp_integer>(to_constant_expr(e));
          if(!value.has_value() || *value < half)
            return {};
          return from_integer(power(2, width) - *value, expr.type());
        };

        if(auto negated = as_negative(rhs))
        {
          rhs = *negated;
          kind = ID_minus;
        }
        else if(i == 1)
        {
          if(auto negated_lhs = as_negative(tmp))
          {
            tmp = rhs;
            rhs = *negated_lhs;
            kind = ID_minus;
          }
        }
      }

      // Multiplying by 0 or 1 and adding 0 cannot overflow; the closed
      // forms contain many such operations, e.g. 1 * x for a monomial x.
      const auto is_value = [](const exprt &e, int value)
      {
        if(!e.is_constant())
          return false;
        const auto v = numeric_cast<mp_integer>(to_constant_expr(e));
        return v.has_value() && *v == value;
      };
      if(
        (kind == ID_mult && (is_value(tmp, 0) || is_value(tmp, 1) ||
                             is_value(rhs, 0) || is_value(rhs, 1))) ||
        ((kind == ID_plus || kind == ID_minus) && is_value(rhs, 0)) ||
        (kind == ID_plus && is_value(tmp, 0)))
      {
        continue;
      }

      binary_overflow_exprt overflow{tmp, kind, rhs};

      fix_types(overflow);

      cases.insert(overflow);
    }
  }
}

void overflow_instrumentert::overflow_expr(const exprt &expr, exprt &overflow)
{
  expr_sett cases;

  overflow_expr(expr, cases);

  overflow=false_exprt();

  for(expr_sett::iterator it=cases.begin();
      it!=cases.end();
      ++it)
  {
    if(overflow==false_exprt())
    {
      overflow=*it;
    }
    else
    {
      overflow=or_exprt(overflow, *it);
    }
  }
}

void overflow_instrumentert::fix_types(binary_exprt &overflow)
{
  typet &t1=overflow.op0().type();
  typet &t2=overflow.op1().type();
  const typet &t=join_types(t1, t2);

  if(t1!=t)
  {
    overflow.op0()=typecast_exprt(overflow.op0(), t);
  }

  if(t2!=t)
  {
    overflow.op1()=typecast_exprt(overflow.op1(), t);
  }
}

void overflow_instrumentert::accumulate_overflow(
  goto_programt::targett t,
  const exprt &expr,
  goto_programt::targetst &added)
{
  goto_programt::targett assignment = program.insert_after(
    t,
    goto_programt::make_assignment(overflow_var, or_exprt(overflow_var, expr)));
  assignment->swap(*t);

  added.push_back(assignment);
}
