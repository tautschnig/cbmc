/*******************************************************************\

Module: Export of integer transition systems

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Export of integer transition systems

#include "its_export.h"

#include "its.h"

#include <cctype>
#include <ostream>
#include <set>
#include <sstream>

namespace
{
/// Identifiers of the exported ITS.
class export_namest
{
public:
  explicit export_namest(const itst &its)
  {
    for(its_vart v = 0; v < its.variables().size(); ++v)
      variables.push_back(fresh(id2string(its.variable(v).name)));
    for(its_locationt l = 0; l < its.locations().size(); ++l)
      locations.push_back(fresh(id2string(its.location(l).name)));
  }

  /// \return a valid identifier based on \p name not used so far
  std::string fresh(const std::string &name)
  {
    std::string result;
    for(const char c : name)
    {
      if(std::isalnum(static_cast<unsigned char>(c)) || c == '_')
        result += c;
      else
        result += '_';
    }
    if(result.empty() || !std::isalpha(static_cast<unsigned char>(result[0])))
      result = "v" + result;
    // names that are keywords or operators of SMT-LIB or the KoAT format
    static const std::set<std::string> reserved{"and",        "or",
                                                "not",        "ite",
                                                "let",        "true",
                                                "false",      "div",
                                                "mod",        "abs",
                                                "exp",        "Int",
                                                "Bool",       "fun",
                                                "rule",       "VAR",
                                                "RULES",      "GOAL",
                                                "max",        "min",
                                                "rem",        "xor",
                                                "exists",     "forall",
                                                "STARTTERM",  "FUNCTIONSYMBOLS",
                                                "COMPLEXITY", "format",
                                                "theory"};
    if(reserved.count(result) != 0)
      result = "v_" + result;
    std::string candidate = result;
    for(std::size_t i = 2; used.count(candidate) != 0; ++i)
      candidate = result + "_" + std::to_string(i);
    used.insert(candidate);
    return candidate;
  }

  std::vector<std::string> variables;
  std::vector<std::string> locations;

private:
  std::set<std::string> used;
};

/// A transition to print: the ITS transition, or a part of a cost gadget.
struct printed_rulet
{
  std::string source;
  std::string target;
  const its_conjunctiont *guard;
  /// Arguments of the target, as polynomials over ITS variables; the
  /// counter (if any) is the last argument
  std::vector<its_polynomialt> arguments;
  /// Extra constraint on the counter, printed in addition to the guard
  std::optional<its_constraintt> counter_constraint;
  its_polynomialt cost;
};

/// Arguments of every location and the rules, with cost gadgets.
struct export_systemt
{
  std::vector<its_vart> arguments;
  std::optional<its_vart> counter;
  std::vector<std::string> extra_locations;
  std::vector<printed_rulet> rules;
};

export_systemt
build_system(const itst &its, export_namest &names, bool expand_costs)
{
  export_systemt system;
  system.arguments = its.state_variables();
  const its_polynomialt one = its_polynomialt::constant(1);

  bool need_counter = false;
  if(expand_costs)
  {
    for(const auto &t : its.transitions())
      if(t.cost != one)
        need_counter = true;
  }
  // the counter is the index one past the last ITS variable
  const its_vart counter = its.variables().size();
  if(need_counter)
  {
    system.counter = counter;
    names.variables.push_back(names.fresh("cost_counter"));
  }

  for(its_transitiont t = 0; t < its.transitions().size(); ++t)
  {
    const auto &info = its.transition(t);
    const std::string &source = names.locations[info.source];
    const std::string &target = names.locations[info.target];
    std::vector<its_polynomialt> post;
    for(const auto v : system.arguments)
      post.push_back(info.post_value(v));

    if(!expand_costs || info.cost == one)
    {
      if(system.counter)
        post.push_back(its_polynomialt::variable(counter));
      system.rules.push_back(
        printed_rulet{source, target, &info.guard, post, {}, info.cost});
      continue;
    }

    const std::string gadget =
      names.fresh(source + "_cost_t" + std::to_string(t));
    system.extra_locations.push_back(gadget);
    std::vector<its_polynomialt> enter = post;
    enter.push_back(info.cost - its_polynomialt::constant(2));
    system.rules.push_back(
      printed_rulet{source, gadget, &info.guard, enter, {}, one});

    static const its_conjunctiont no_guard;
    const its_polynomialt c = its_polynomialt::variable(counter);
    std::vector<its_polynomialt> identity;
    for(const auto v : system.arguments)
      identity.push_back(its_polynomialt::variable(v));
    std::vector<its_polynomialt> count = identity;
    count.push_back(c - one);
    system.rules.push_back(printed_rulet{
      gadget, gadget, &no_guard, count, its_constraintt::ge(c, one), one});
    std::vector<its_polynomialt> leave = identity;
    leave.push_back(c);
    system.rules.push_back(printed_rulet{
      gadget,
      target,
      &no_guard,
      leave,
      its_constraintt::le(c, its_polynomialt::constant(0)),
      one});
  }
  return system;
}

/// Prints an integer in SMT-LIB syntax.
std::string smt_integer(const mp_integer &value)
{
  if(value < 0)
  {
    mp_integer abs = value;
    abs.negate();
    return "(- " + integer2string(abs) + ")";
  }
  return integer2string(value);
}

/// Prints a polynomial in SMT-LIB syntax.
std::string
smt_polynomial(const its_polynomialt &p, const std::vector<std::string> &names)
{
  std::vector<std::string> terms;
  std::optional<std::string> constant;
  for(const auto &term : p.terms())
  {
    if(term.first.empty())
    {
      constant = smt_integer(term.second);
      continue;
    }
    std::vector<std::string> factors;
    if(term.first.empty() || term.second != 1)
      factors.push_back(smt_integer(term.second));
    for(const auto &factor : term.first)
      for(std::size_t i = 0; i < factor.second; ++i)
        factors.push_back(names.at(factor.first));
    if(factors.size() == 1)
      terms.push_back(factors.front());
    else
    {
      std::string product = "(*";
      for(const auto &f : factors)
        product += " " + f;
      terms.push_back(product + ")");
    }
  }
  // print the constant last, as in `(+ x (- 1))`
  if(constant.has_value())
    terms.push_back(*constant);
  if(terms.empty())
    return "0";
  if(terms.size() == 1)
    return terms.front();
  std::string sum = "(+";
  for(const auto &t : terms)
    sum += " " + t;
  return sum + ")";
}

/// Prints a constraint in SMT-LIB syntax.
std::string
smt_constraint(const its_constraintt &c, const std::vector<std::string> &names)
{
  switch(c.kind())
  {
  case its_constraintt::kindt::TRUE:
    return "true";
  case its_constraintt::kindt::FALSE:
    return "false";
  case its_constraintt::kindt::GE:
    return "(>= " + smt_polynomial(c.lhs(), names) + " " +
           smt_integer(c.bound()) + ")";
  case its_constraintt::kindt::LE:
    return "(<= " + smt_polynomial(c.lhs(), names) + " " +
           smt_integer(c.bound()) + ")";
  case its_constraintt::kindt::EQ:
    return "(= " + smt_polynomial(c.lhs(), names) + " " +
           smt_integer(c.bound()) + ")";
  }
  UNREACHABLE;
}

/// All constraints of a rule.
std::vector<its_constraintt> rule_constraints(const printed_rulet &rule)
{
  std::vector<its_constraintt> result = rule.guard->constraints();
  if(rule.counter_constraint)
    result.push_back(*rule.counter_constraint);
  return result;
}

/// The variables that occur in the guard of a rule, but neither in the
/// arguments of its left-hand side nor of its right-hand side.
std::set<its_vart>
guard_only_variables(const printed_rulet &rule, const export_systemt &system)
{
  std::set<its_vart> vars;
  rule.guard->collect_variables(vars);
  for(const auto &a : rule.arguments)
    for(const auto v : a.variables())
      vars.erase(v);
  for(const auto v : system.arguments)
    vars.erase(v);
  if(system.counter)
    vars.erase(*system.counter);
  return vars;
}
} // namespace

void output_its_ari(const itst &its, std::ostream &out)
{
  export_namest names{its};
  const export_systemt system = build_system(its, names, true);
  const std::vector<std::string> &vnames = names.variables;

  std::vector<its_vart> lhs_args = system.arguments;
  if(system.counter)
    lhs_args.push_back(*system.counter);

  out << "(format LCTRS)\n(theory Ints)\n";
  std::string sort = "(->";
  for(std::size_t i = 0; i < lhs_args.size(); ++i)
    sort += " Int";
  sort += " Int)";
  for(const auto &l : names.locations)
    out << "(fun " << l << ' ' << sort << ")\n";
  for(const auto &l : system.extra_locations)
    out << "(fun " << l << ' ' << sort << ")\n";
  out << "(entrypoint " << names.locations.at(its.entry()) << ")\n";

  auto term = [&](const std::string &f, const std::vector<std::string> &args)
  {
    if(args.empty())
      return f;
    std::string result = "(" + f;
    for(const auto &a : args)
      result += " " + a;
    return result + ")";
  };

  std::vector<std::string> lhs_names;
  for(const auto v : lhs_args)
    lhs_names.push_back(vnames.at(v));

  for(const auto &rule : system.rules)
  {
    std::vector<std::string> rhs_args;
    for(const auto &a : rule.arguments)
      rhs_args.push_back(smt_polynomial(a, vnames));
    out << "(rule " << term(rule.source, lhs_names) << ' '
        << term(rule.target, rhs_args);
    const auto constraints = rule_constraints(rule);
    std::string guard;
    if(constraints.size() == 1)
      guard = smt_constraint(constraints.front(), vnames);
    else if(!constraints.empty())
    {
      guard = "(and";
      for(const auto &c : constraints)
        guard += ' ' + smt_constraint(c, vnames);
      guard += ')';
    }
    // Temporaries that occur in the guard only are bound by an existential
    // quantifier: LoAT rejects free variables that occur in the guard only.
    const auto guard_only = guard_only_variables(rule, system);
    if(!guard_only.empty())
    {
      std::string binders;
      for(const auto v : guard_only)
        binders += (binders.empty() ? "(" : " (") + vnames.at(v) + " Int)";
      guard = "(exists (" + binders + ") " + guard + ")";
    }
    if(!guard.empty())
      out << " :guard " << guard;
    out << ")\n";
  }
}

void output_its_koat(const itst &its, std::ostream &out)
{
  export_namest names{its};
  const export_systemt system = build_system(its, names, false);
  const std::vector<std::string> &vnames = names.variables;
  auto name = [&vnames](its_vart v) { return vnames.at(v); };

  out << "(GOAL COMPLEXITY)\n";
  out << "(STARTTERM (FUNCTIONSYMBOLS " << names.locations.at(its.entry())
      << "))\n";
  out << "(VAR";
  for(const auto &v : vnames)
    out << ' ' << v;
  out << ")\n(RULES\n";

  std::string lhs_args;
  for(const auto v : system.arguments)
    lhs_args += (lhs_args.empty() ? "" : ",") + vnames.at(v);

  const its_polynomialt one = its_polynomialt::constant(1);
  for(const auto &rule : system.rules)
  {
    out << "  " << rule.source << '(' << lhs_args << ')';
    if(rule.cost == one)
      out << " -> ";
    else
      out << " -{" << rule.cost.to_string(name) << "}> ";
    out << rule.target << '(';
    bool first = true;
    for(const auto &a : rule.arguments)
    {
      out << (first ? "" : ",") << a.to_string(name);
      first = false;
    }
    out << ')';
    const auto constraints = rule_constraints(rule);
    if(!constraints.empty())
    {
      out << " :|: ";
      first = true;
      for(const auto &c : constraints)
      {
        out << (first ? "" : " && ") << c.to_string(name);
        first = false;
      }
    }
    out << '\n';
  }
  out << ")\n";
}
