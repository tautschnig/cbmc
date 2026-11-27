/*******************************************************************\

Module: Loop Acceleration

Author: Kiro

\*******************************************************************/

/// \file
/// Exact closed forms for loop paths with triangular polynomial updates

#include "closed_form_solver.h"

#include <util/arith_tools.h>
#include <util/bitvector_expr.h>
#include <util/bitvector_types.h>
#include <util/expr_util.h>
#include <util/find_symbols.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>

#include <algorithm>
#include <limits>

/// Closed forms of higher degree are not attempted.
static const std::size_t max_degree = 8;

static bool is_integer_type(const typet &type)
{
  return type.id() == ID_signedbv || type.id() == ID_unsignedbv;
}

void closed_form_solvert::execute(const patht &path)
{
  for(const auto &node : path)
  {
    const auto &instruction = *node.loc;
    if(instruction.is_assign())
    {
      const exprt &lhs = instruction.assign_lhs();
      if(lhs.id() == ID_symbol)
        modified.insert(to_symbol_expr(lhs).get_identifier());
      else
        writes_memory = true;
    }
    else if(instruction.is_decl())
      modified.insert(instruction.decl_symbol().get_identifier());
  }

  for(const auto &node : path)
  {
    // The guard of a node is evaluated before its instruction, as in
    // acceleration_utilst::precondition.
    if(node.guard.is_not_nil() && !node.guard.is_true())
      conditions.push_back(substitute(node.guard));

    const auto &instruction = *node.loc;
    if(instruction.is_assign())
    {
      const exprt &lhs = instruction.assign_lhs();
      if(lhs.id() == ID_symbol)
      {
        final_state[to_symbol_expr(lhs).get_identifier()] =
          substitute(instruction.assign_rhs());
      }
    }
    else if(instruction.is_decl())
    {
      const symbol_exprt &symbol = instruction.decl_symbol();
      final_state[symbol.get_identifier()] =
        side_effect_expr_nondett{symbol.type(), symbol.source_location()};
    }
    else if(instruction.is_assume() || instruction.is_assert())
      conditions.push_back(substitute(instruction.condition()));
    else if(
      instruction.is_other() &&
      instruction.get_other().get_statement() == ID_expression &&
      !has_subexpr(instruction.get_other(), ID_side_effect))
    {
      // An expression without side effects, such as the arguments of a
      // removed call to a function without body.
    }
    else if(
      !instruction.is_goto() && !instruction.is_skip() &&
      !instruction.is_location() && !instruction.is_dead() &&
      !instruction.is_end_function())
    {
      unsupported = true;
    }
  }
}

exprt closed_form_solvert::substitute(const exprt &expr) const
{
  if(expr.id() == ID_symbol)
  {
    const auto it = final_state.find(to_symbol_expr(expr).get_identifier());
    return it == final_state.end() ? expr : it->second;
  }

  exprt result = expr;
  for(auto &op : result.operands())
    op = substitute(op);
  return result;
}

bool closed_form_solvert::is_loop_invariant(const exprt &expr) const
{
  for(const auto &identifier : find_symbol_identifiers(expr))
  {
    if(modified.find(identifier) != modified.end())
      return false;
  }

  return !has_subexpr(
    expr,
    [this](const exprt &e)
    {
      return e.id() == ID_side_effect ||
             (writes_memory &&
              (e.id() == ID_index || e.id() == ID_dereference ||
               e.id() == ID_member));
    });
}

std::size_t closed_form_solvert::get_atom(const exprt &expr)
{
  const auto entry = atom_index.insert({expr, atoms.size()});
  if(entry.second)
    atoms.push_back(expr);
  return entry.first->second;
}

bool closed_form_solvert::atom_is_non_negative(std::size_t index) const
{
  return atoms.at(index).type().id() == ID_unsignedbv;
}

bool closed_form_solvert::to_polynomial(
  const exprt &expr,
  std::size_t precision,
  newton_polynomialt &result)
{
  const typet &type = expr.type();
  if(!is_integer_type(type))
    return false;

  const std::size_t width = to_bitvector_type(type).get_width();
  if(precision > width)
    return false;

  if(expr.is_constant())
  {
    const auto value = numeric_cast<mp_integer>(to_constant_expr(expr));
    if(!value.has_value())
      return false;
    result = newton_polynomialt::constant(*value);
    return true;
  }

  if(
    expr.id() == ID_symbol &&
    modified.find(to_symbol_expr(expr).get_identifier()) != modified.end())
  {
    // The value of an assigned variable at the start of the iteration.
    result = newton_polynomialt::atom(get_atom(expr));
    if(subterms != nullptr)
      subterms->push_back(result);
    return true;
  }

  if(is_loop_invariant(expr))
  {
    // Fold constants such as casts of literals, which helps the sign
    // analysis.
    const exprt simplified = simplify_expr(expr, ns);
    if(simplified.is_constant())
    {
      const auto value = numeric_cast<mp_integer>(to_constant_expr(simplified));
      if(value.has_value())
      {
        result = newton_polynomialt::constant(*value);
        return true;
      }
    }
    result = newton_polynomialt::atom(get_atom(expr));
    return true;
  }

  if(expr.id() == ID_plus || expr.id() == ID_minus || expr.id() == ID_mult)
  {
    if(expr.operands().empty())
      return false;
    for(const auto &op : expr.operands())
    {
      if(op.type() != type)
        return false;
    }

    newton_polynomialt accumulated;
    if(!to_polynomial(expr.operands().front(), precision, accumulated))
      return false;
    for(std::size_t i = 1; i < expr.operands().size(); ++i)
    {
      newton_polynomialt operand;
      if(!to_polynomial(expr.operands()[i], precision, operand))
        return false;
      if(expr.id() == ID_plus)
        accumulated += operand;
      else if(expr.id() == ID_minus)
        accumulated -= operand;
      else
        accumulated = accumulated * operand;
      if(subterms != nullptr)
        subterms->push_back(accumulated);
    }
    result = accumulated;
    return true;
  }

  if(expr.id() == ID_unary_minus)
  {
    // The overflow instrumentation does not check unsigned negation, so its
    // integer value is not known to be the bit-vector value.
    if(subterms != nullptr && type.id() == ID_unsignedbv)
      return false;
    if(!to_polynomial(to_unary_minus_expr(expr).op(), precision, result))
      return false;
    result = -result;
    if(subterms != nullptr)
      subterms->push_back(result);
    return true;
  }

  if(expr.id() == ID_typecast)
  {
    const exprt &op = to_typecast_expr(expr).op();
    if(!is_integer_type(op.type()))
      return false;
    // A cast that widens a loop-varying value depends on more than the low
    // bits of that value, so the closed form would not be exact modulo
    // 2^precision.
    const std::size_t op_width = to_bitvector_type(op.type()).get_width();
    if(width > op_width && precision > op_width)
    {
      // The integer polynomial of op is congruent to its value modulo
      // 2^op_width. If it is in the range of op's type, it is op's value,
      // and the widened value, too. Record that obligation; the accelerator
      // assumes it (see exactness_condition). Casts in path conditions and
      // in sub-terms are not exact this way.
      if(obligations == nullptr || subterms != nullptr)
        return false;
      if(!to_polynomial(op, op_width, result))
        return false;
      obligations->push_back({result, op.type()});
      return true;
    }
    if(!to_polynomial(op, std::min(precision, op_width), result))
      return false;
    if(subterms != nullptr)
      subterms->push_back(result);
    return true;
  }

  return false;
}

void closed_form_solvert::solve(const patht &path)
{
  execute(path);
  if(unsupported)
    return;

  // Updates of the form x := x + p with p free of x.
  std::map<irep_idt, std::pair<newton_polynomialt, newton_polynomialt>> updates;
  std::map<irep_idt, symbol_exprt> symbols;

  for(const auto &node : path)
  {
    if(node.loc->is_assign() && node.loc->assign_lhs().id() == ID_symbol)
    {
      const symbol_exprt &lhs = to_symbol_expr(node.loc->assign_lhs());
      symbols.insert({lhs.get_identifier(), lhs});
    }
  }

  for(const auto &entry : final_state)
  {
    const auto symbol_it = symbols.find(entry.first);
    if(symbol_it == symbols.end() || !is_integer_type(symbol_it->second.type()))
      continue;

    const symbol_exprt &x = symbol_it->second;
    newton_polynomialt update;
    std::vector<range_obligationt> update_obligations;
    obligations = &update_obligations;
    const bool converted = to_polynomial(
      entry.second, to_bitvector_type(x.type()).get_width(), update);
    obligations = nullptr;
    if(!converted)
      continue;

    const std::size_t x_index = get_atom(x);
    newton_polynomialt increment = update;
    increment -= newton_polynomialt::atom(x_index);
    if(increment.contains_atom(x_index))
      continue;

    updates.insert({entry.first, {update, increment}});
    if(!update_obligations.empty())
      obligations_of[entry.first] = std::move(update_obligations);
  }

  // Solve in an order in which every variable comes after the variables its
  // increment depends on.
  std::set<irep_idt> failed;
  bool progress = true;
  while(progress)
  {
    progress = false;
    for(const auto &entry : updates)
    {
      const irep_idt &identifier = entry.first;
      if(
        closed_forms.find(identifier) != closed_forms.end() ||
        failed.find(identifier) != failed.end())
      {
        continue;
      }

      // The variables read by the update's range obligations must be solved,
      // too (or be the variable itself).
      const auto increment_atoms = entry.second.second.atoms();
      std::set<std::size_t> reads{
        increment_atoms.begin(), increment_atoms.end()};
      const auto obligations_it = obligations_of.find(identifier);
      if(obligations_it != obligations_of.end())
      {
        for(const auto &obligation : obligations_it->second)
        {
          for(const std::size_t index : obligation.value.atoms())
          {
            if(index != get_atom(symbols.at(identifier)))
              reads.insert(index);
          }
        }
      }

      bool ready = true;
      for(const std::size_t index : reads)
      {
        const exprt &atom = atoms[index];
        if(
          atom.id() == ID_symbol &&
          modified.find(to_symbol_expr(atom).get_identifier()) !=
            modified.end() &&
          closed_forms.find(to_symbol_expr(atom).get_identifier()) ==
            closed_forms.end())
        {
          ready = false;
        }
      }
      if(!ready)
        continue;

      const std::size_t x_index = get_atom(symbols.at(identifier));
      newton_polynomialt closed = newton_polynomialt::atom(x_index);
      closed += entry.second.second.substitute(substitution).summation();

      // Check the recurrence X(n + 1) = u(X(n)) and X(0) = x symbolically.
      auto with_x = substitution;
      with_x[x_index] = closed;
      if(
        closed.degree() > max_degree ||
        !(entry.second.first.substitute(with_x) == closed.shift()) ||
        !(closed.coefficient(0) ==
          newton_polynomialt::atom(x_index).coefficient(0)))
      {
        failed.insert(identifier);
        continue;
      }

      // The range obligations of the update, as polynomials in the
      // iteration: each must be monotone, so that it holds at all iterations
      // 0 <= t < n if it holds at the first and the last one.
      std::vector<range_obligationt> in_n;
      bool obligations_monotone = true;
      if(obligations_it != obligations_of.end())
      {
        for(const auto &obligation : obligations_it->second)
        {
          newton_polynomialt value = obligation.value.substitute(with_x);
          if(!value.is_monotone([this](std::size_t index)
                                { return atom_is_non_negative(index); }))
          {
            obligations_monotone = false;
            break;
          }
          in_n.push_back({std::move(value), obligation.type});
        }
      }
      if(!obligations_monotone)
      {
        failed.insert(identifier);
        continue;
      }

      closed_forms[identifier] = closed;
      substitution[x_index] = closed;
      range_obligations.insert(
        range_obligations.end(), in_n.begin(), in_n.end());
      progress = true;
    }
  }
}

bool closed_form_solvert::has_closed_form(const exprt &target) const
{
  return target.id() == ID_symbol &&
         closed_forms.find(to_symbol_expr(target).get_identifier()) !=
           closed_forms.end();
}

const newton_polynomialt &
closed_form_solvert::closed_form(const exprt &target) const
{
  PRECONDITION(has_closed_form(target));
  return closed_forms.at(to_symbol_expr(target).get_identifier());
}

bool closed_form_solvert::is_nonlinear(const exprt &target) const
{
  return closed_form(target).degree() >= 2;
}

/// \return an expression for C(\p n, \p k), computed in a signed bit-vector
///   type of width \p width; exact when the product does not overflow,
///   because a product of k consecutive integers is divisible by k!
static exprt binomial_expr(const exprt &n, std::size_t k, std::size_t width)
{
  const signedbv_typet type{width};
  const typecast_exprt wide_n{n, type};
  exprt product = wide_n;
  for(std::size_t i = 1; i < k; ++i)
    product = mult_exprt{product, minus_exprt{wide_n, from_integer(i, type)}};
  return div_exprt{
    product, from_integer(newton_polynomialt::factorial(k), type)};
}

bool closed_form_solvert::to_polynomial(
  const exprt &target,
  polynomialt &result) const
{
  const newton_polynomialt &closed = closed_form(target);

  // The binomials are computed as n (n - 1) ... (n - k + 1) / k!. The widest
  // value involved needs one more bit as a signed value, the product before
  // the division needs about log2(k!) more bits than the binomial, and two
  // more bits leave room for terms that partially cancel. Arithmetic that
  // overflows this type is assumed not to happen, which only loses
  // iterations whose values (almost) overflow the target anyway, while a
  // wider type makes the multiplications more expensive for the solver.
  std::size_t width = std::max(
    to_bitvector_type(target.type()).get_width(),
    to_bitvector_type(loop_counter.type()).get_width());
  for(const std::size_t index : closed.atoms())
  {
    width = std::max(width, to_bitvector_type(atoms[index].type()).get_width());
  }
  width += 3 + address_bits(newton_polynomialt::factorial(closed.degree()));

  result.monomials.clear();
  for(const auto &term : closed.terms)
  {
    exprt basis = nil_exprt{};
    if(term.first == 1)
      basis = loop_counter;
    else if(term.first >= 2)
      basis = binomial_expr(loop_counter, term.first, width);

    for(const auto &monomial : term.second)
    {
      if(
        monomial.second < std::numeric_limits<int>::min() ||
        monomial.second > std::numeric_limits<int>::max())
      {
        return false;
      }

      monomialt m;
      m.coeff = numeric_cast_v<int>(monomial.second);
      for(const auto &factor : monomial.first)
      {
        monomialt::termt t;
        t.var = atoms[factor.first];
        t.exp = static_cast<unsigned>(factor.second);
        m.terms.push_back(t);
      }
      if(basis.is_not_nil())
      {
        monomialt::termt t;
        t.var = basis;
        t.exp = 1;
        m.terms.push_back(t);
      }
      std::sort(
        m.terms.begin(),
        m.terms.end(),
        [](const monomialt::termt &a, const monomialt::termt &b)
        { return a.var.compare(b.var) < 0; });
      result.add(m);
    }
  }

  if(result.monomials.empty())
    return false;

  // The existing acceleration code substitutes the polynomials for their
  // variables, which needs matching types. Polynomials of degree 1 keep the
  // form of fitted ones where the types match, which code that recognises
  // linear array indices relies on. Otherwise the closed form becomes a
  // single term: the wide expression cast to the type of the target.
  const exprt wide = result.to_expr();
  if(closed.degree() <= 1 && wide.type() == target.type())
  {
    // polynomialt::to_expr negates a leading monomial with a negative
    // coefficient, which for an unsigned type is an overflow that the
    // accelerator would assume not to happen: start with positive ones.
    std::stable_partition(
      result.monomials.begin(),
      result.monomials.end(),
      [](const monomialt &m) { return m.coeff > 0; });
    return true;
  }

  monomialt m;
  m.coeff = 1;
  monomialt::termt t;
  t.var = wide.type() == target.type()
            ? wide
            : static_cast<exprt>(typecast_exprt{wide, target.type()});
  t.exp = 1;
  m.terms.push_back(t);
  result.monomials.clear();
  result.monomials.push_back(m);
  return true;
}

exprt closed_form_solvert::to_wide_expr(
  const newton_polynomialt &polynomial,
  const exprt &n,
  std::size_t min_width) const
{
  std::size_t width =
    std::max(min_width, to_bitvector_type(loop_counter.type()).get_width());
  for(const std::size_t index : polynomial.atoms())
  {
    width = std::max(width, to_bitvector_type(atoms[index].type()).get_width());
  }
  width += 3 + address_bits(newton_polynomialt::factorial(polynomial.degree()));
  const signedbv_typet type{width};

  exprt result = from_integer(0, type);
  for(const auto &term : polynomial.terms)
  {
    for(const auto &monomial : term.second)
    {
      exprt product = from_integer(monomial.second, type);
      for(const auto &factor : monomial.first)
      {
        for(std::size_t e = 0; e < factor.second; ++e)
          product =
            mult_exprt{product, typecast_exprt{atoms[factor.first], type}};
      }
      if(term.first == 1)
        product = mult_exprt{product, typecast_exprt{n, type}};
      else if(term.first >= 2)
        product = mult_exprt{product, binomial_expr(n, term.first, width)};
      result = plus_exprt{result, product};
    }
  }
  return result;
}

bool closed_form_solvert::monotone_on_iterations(const newton_polynomialt &p)
{
  if(p.is_monotone([this](std::size_t index)
                   { return atom_is_non_negative(index); }))
  {
    return true;
  }

  // A polynomial of degree 2 has an affine forward difference, which has the
  // same sign at all iterations in between if it has the same sign at the
  // first and the last one; the accelerator assumes that.
  if(p.degree() != 2)
    return false;
  side_conditions.push_back(p.difference());
  return true;
}

exprt closed_form_solvert::side_condition() const
{
  exprt::operandst conjuncts;
  const exprt last =
    minus_exprt{loop_counter, from_integer(1, loop_counter.type())};
  for(const auto &difference : side_conditions)
  {
    const exprt at_first =
      to_wide_expr(difference, from_integer(0, loop_counter.type()));
    const exprt at_last = to_wide_expr(difference, last);
    const exprt zero = from_integer(0, at_first.type());
    conjuncts.push_back(or_exprt{
      and_exprt{
        binary_relation_exprt{at_first, ID_ge, zero},
        binary_relation_exprt{at_last, ID_ge, zero}},
      and_exprt{
        binary_relation_exprt{at_first, ID_le, zero},
        binary_relation_exprt{at_last, ID_le, zero}}});
  }
  return conjunction(conjuncts);
}

exprt closed_form_solvert::exactness_condition() const
{
  exprt::operandst conjuncts;
  const exprt zero_n = from_integer(0, loop_counter.type());
  const exprt last =
    minus_exprt{loop_counter, from_integer(1, loop_counter.type())};

  for(const auto &obligation : range_obligations)
  {
    const auto &type = to_integer_bitvector_type(obligation.type);
    // The wide type must also hold the bounds of the obligation's type.
    const std::size_t min_width = type.get_width() + 2;
    exprt::operandst in_range;
    for(const exprt &t : {zero_n, last})
    {
      const exprt value = to_wide_expr(obligation.value, t, min_width);
      in_range.push_back(binary_relation_exprt{
        from_integer(type.smallest(), value.type()), ID_le, value});
      in_range.push_back(binary_relation_exprt{
        value, ID_le, from_integer(type.largest(), value.type())});
    }
    conjuncts.push_back(
      or_exprt{equal_exprt{loop_counter, zero_n}, conjunction(in_range)});
  }

  return conjunction(conjuncts);
}

bool closed_form_solvert::to_polynomial_in_n(
  const exprt &expr,
  newton_polynomialt &result)
{
  newton_polynomialt polynomial;
  if(!to_polynomial(expr, 0, polynomial))
    return false;

  for(const std::size_t index : polynomial.atoms())
  {
    const exprt &atom = atoms[index];
    if(
      atom.id() == ID_symbol &&
      modified.find(to_symbol_expr(atom).get_identifier()) != modified.end() &&
      substitution.find(index) == substitution.end())
    {
      return false;
    }
  }

  result = polynomial.substitute(substitution);
  return true;
}

/// Direction of a polynomial in n.
enum class directiont
{
  CONSTANT,
  NON_DECREASING,
  NON_INCREASING,
  MONOTONE,
  UNKNOWN
};

static directiont direction(
  const newton_polynomialt &p,
  const std::function<bool(std::size_t)> &non_negative)
{
  if(p.degree() == 0)
    return directiont::CONSTANT;
  if(!p.is_monotone(non_negative))
    return directiont::UNKNOWN;

  // Find the direction from the signs of the forward difference; an affine
  // p whose slope has an unknown sign is monotone in an unknown direction.
  bool non_decreasing = true;
  bool non_increasing = true;
  for(const auto &term : p.difference().terms)
  {
    for(const auto &monomial : term.second)
    {
      bool atoms_non_negative = true;
      for(const auto &factor : monomial.first)
      {
        if(factor.second % 2 != 0 && !non_negative(factor.first))
          atoms_non_negative = false;
      }
      if(!atoms_non_negative || monomial.second < 0)
        non_decreasing = false;
      if(!atoms_non_negative || monomial.second > 0)
        non_increasing = false;
    }
  }
  if(non_decreasing)
    return directiont::NON_DECREASING;
  if(non_increasing)
    return directiont::NON_INCREASING;
  return directiont::MONOTONE;
}

closed_form_solvert::shapet
closed_form_solvert::classify_relation(const exprt &relation, bool negated)
{
  const auto &binary = to_binary_expr(relation);
  newton_polynomialt lhs, rhs;
  if(
    !to_polynomial_in_n(binary.lhs(), lhs) ||
    !to_polynomial_in_n(binary.rhs(), rhs))
  {
    return shapet::UNKNOWN;
  }

  // lhs < rhs iff d > 0, with d = rhs - lhs
  newton_polynomialt d = rhs;
  d -= lhs;

  irep_idt id = relation.id();
  if(negated)
  {
    if(id == ID_lt)
      id = ID_ge;
    else if(id == ID_ge)
      id = ID_lt;
    else if(id == ID_le)
      id = ID_gt;
    else if(id == ID_gt)
      id = ID_le;
    else if(id == ID_equal)
      id = ID_notequal;
    else
      id = ID_equal;
  }

  const directiont dir = direction(
    d, [this](std::size_t index) { return atom_is_non_negative(index); });

  if(dir == directiont::CONSTANT)
    return shapet::CONSTANT;
  if(id == ID_notequal)
    return shapet::UNKNOWN;
  if(dir == directiont::UNKNOWN)
    return monotone_on_iterations(d) ? shapet::INTERVAL : shapet::UNKNOWN;
  if(id == ID_equal || dir == directiont::MONOTONE)
    return shapet::INTERVAL;

  // d > 0 and d >= 0 are UP for non-decreasing d.
  const bool d_positive = id == ID_lt || id == ID_le;
  return (d_positive == (dir == directiont::NON_DECREASING)) ? shapet::UP
                                                             : shapet::DOWN;
}

closed_form_solvert::shapet
closed_form_solvert::classify_overflow(const exprt &overflow, bool negated)
{
  newton_polynomialt result;
  if(overflow.id() == ID_overflow_unary_minus)
  {
    if(!to_polynomial_in_n(to_unary_expr(overflow).op(), result))
      return shapet::UNKNOWN;
    result = -result;
  }
  else
  {
    const auto &binary = to_binary_expr(overflow);
    newton_polynomialt rhs;
    if(
      !to_polynomial_in_n(binary.lhs(), result) ||
      !to_polynomial_in_n(binary.rhs(), rhs))
    {
      return shapet::UNKNOWN;
    }
    if(overflow.id() == ID_overflow_plus)
      result += rhs;
    else if(overflow.id() == ID_overflow_minus)
      result -= rhs;
    else
      result = result * rhs;
  }

  if(result.degree() == 0)
    return shapet::CONSTANT;
  if(!monotone_on_iterations(result))
    return shapet::UNKNOWN;

  // No overflow means that a monotone value is within two bounds.
  return negated ? shapet::INTERVAL : shapet::UNKNOWN;
}

static closed_form_solvert::shapet
combine(closed_form_solvert::shapet a, closed_form_solvert::shapet b, bool conj)
{
  using shapet = closed_form_solvert::shapet;
  if(a == shapet::CONSTANT)
    return b;
  if(b == shapet::CONSTANT)
    return a;
  if(a == shapet::UNKNOWN || b == shapet::UNKNOWN)
    return shapet::UNKNOWN;
  if(a == b && a != shapet::INTERVAL)
    return a;
  return conj ? shapet::INTERVAL : shapet::UNKNOWN;
}

closed_form_solvert::shapet
closed_form_solvert::classify(const exprt &condition, bool negated)
{
  if(condition.is_constant() || is_loop_invariant(condition))
    return shapet::CONSTANT;

  if(condition.id() == ID_not)
    return classify(to_not_expr(condition).op(), !negated);

  if(condition.id() == ID_and || condition.id() == ID_or)
  {
    const bool conj = (condition.id() == ID_and) != negated;
    shapet result = shapet::CONSTANT;
    for(const auto &op : condition.operands())
      result = combine(result, classify(op, negated), conj);
    return result;
  }

  if(condition.id() == ID_implies)
  {
    // a => b is !a || b
    const auto &implies = to_implies_expr(condition);
    return combine(
      classify(implies.lhs(), !negated),
      classify(implies.rhs(), negated),
      negated);
  }

  if(
    condition.id() == ID_lt || condition.id() == ID_le ||
    condition.id() == ID_gt || condition.id() == ID_ge ||
    condition.id() == ID_equal || condition.id() == ID_notequal)
  {
    return classify_relation(condition, negated);
  }

  if(
    condition.id() == ID_overflow_plus || condition.id() == ID_overflow_minus ||
    condition.id() == ID_overflow_mult ||
    condition.id() == ID_overflow_unary_minus)
  {
    return classify_overflow(condition, negated);
  }

  return shapet::UNKNOWN;
}

bool closed_form_solvert::feasible_iterations_form_interval(const patht &path)
{
  (void)path;
  if(unsupported)
    return false;

  // Argument. Let S_j be the state at the start of iteration j when the
  // path's update is applied j times as bit-vector operations, and X(j) the
  // integer closed forms, so that S_j = X(j) mod 2^w for every j (see the
  // class documentation). The accelerator assumes that the path is feasible
  // at S_0 and at the state computed from X(n - 1), and that evaluating the
  // closed forms at n - 1 and n does not overflow, so X(n - 1) and X(n) are
  // in range. The path's conditions include the overflow checks that the
  // accelerator inserted for every arithmetic operation of the loop body.
  // If every closed form read on the path and every arithmetic sub-term of
  // the conditions is monotone in j, then all of them are in range for
  // 0 <= j < n (between their values at the ends), so the bit-vector
  // conditions equal the integer ones, which are Boolean combinations of
  // monotone polynomial (in)equalities. A conjunction of conditions that are
  // each true at an interval of iterations is true at an interval, which
  // contains 0 and n - 1, so the path is feasible at every j < n.
  // Polynomials of degree 2 that are not monotone for all values of the
  // atoms are monotone on the iterations 0 to n - 1 under a side condition,
  // see monotone_on_iterations, which the accelerator must also assume.
  std::vector<newton_polynomialt> collected;
  subterms = &collected;
  side_conditions.clear();

  bool result = true;
  for(const auto &condition : conditions)
  {
    if(classify(condition, false) == shapet::UNKNOWN)
    {
      result = false;
      break;
    }
  }

  subterms = nullptr;
  if(!result)
    return false;

  for(const auto &subterm : collected)
  {
    for(const std::size_t index : subterm.atoms())
    {
      const exprt &atom = atoms[index];
      if(
        atom.id() == ID_symbol &&
        modified.find(to_symbol_expr(atom).get_identifier()) !=
          modified.end() &&
        substitution.find(index) == substitution.end())
      {
        return false;
      }
    }

    if(!monotone_on_iterations(subterm.substitute(substitution)))
      return false;
  }

  return true;
}

closed_form_solvert::shapet
closed_form_solvert::condition_shape(const exprt &condition)
{
  if(unsupported)
    return shapet::UNKNOWN;

  // As in feasible_iterations_form_interval: every closed form that the
  // condition reads and every arithmetic sub-term of the condition must be
  // monotone in the iteration, so that their values at the iterations in
  // between lie between those at the first and the last iteration.
  std::vector<newton_polynomialt> collected;
  subterms = &collected;
  side_conditions.clear();
  const shapet shape = classify(condition, false);
  subterms = nullptr;

  if(shape == shapet::UNKNOWN || shape == shapet::CONSTANT)
    return shape;

  for(const auto &subterm : collected)
  {
    for(const std::size_t index : subterm.atoms())
    {
      const exprt &atom = atoms[index];
      if(
        atom.id() == ID_symbol &&
        modified.find(to_symbol_expr(atom).get_identifier()) !=
          modified.end() &&
        substitution.find(index) == substitution.end())
      {
        return shapet::UNKNOWN;
      }
    }

    if(!monotone_on_iterations(subterm.substitute(substitution)))
      return shapet::UNKNOWN;
  }

  return shape;
}
