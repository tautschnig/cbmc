/*******************************************************************\

Module: Fortran Type Checking and Conversion

Author: Kiro

\*******************************************************************/

/// \file
/// Fortran type checking: the execution part (F2023 clause 11) and
/// input/output statements (clause 12).

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/expr_util.h>
#include <util/floatbv_expr.h>
#include <util/pointer_expr.h>
#include <util/simplify_expr.h>
#include <util/std_types.h>
#include <util/symbol.h>

#include "fortran_typecheck.h"

/// A statement label without leading zeros, which are not significant
/// (F2023 6.2.5).
static std::string normalise_label(const std::string &label)
{
  const auto first = label.find_first_not_of('0');
  return first == std::string::npos ? "0" : label.substr(first);
}

irep_idt fortran_typecheckt::new_internal_label(const std::string &prefix)
{
  return "$" + prefix + std::to_string(++next_internal_label);
}

irep_idt fortran_typecheckt::branch_target(
  const std::string &label,
  const source_locationt &location)
{
  const std::string normalised = normalise_label(label);
  if(unit.branch_targets.count(normalised) == 0)
  {
    error(
      location,
      "label " + label + " is not the label of a branch target statement");
  }
  return normalised;
}

/// Whether a labelled statement of this kind may be the target of a
/// branch (F2023 11.2.1): an executable statement other than ELSE IF and
/// ELSE, or the END statement of a construct or program unit.
static bool is_branch_target_kind(fortran_stmt_kindt kind)
{
  using sk = fortran_stmt_kindt;
  static const std::set<sk> not_targets{
    sk::PROGRAM,
    sk::SUBROUTINE,
    sk::FUNCTION,
    sk::FORMAT,
    sk::DATA,
    sk::ELSE_IF,
    sk::ELSE,
    sk::ENTRY,
    sk::CASE};
  return not_targets.count(kind) == 0;
}

/// the ASSIGN statements of \p stmt, including the action of a logical IF
static void collect_assigned_labels(
  const fortran_stmtt &stmt,
  std::set<std::string> &labels)
{
  if(stmt.kind == fortran_stmt_kindt::ASSIGN)
    labels.insert(normalise_label(stmt.get<fortran_goto_stmtt>().labels[0]));
  else if(stmt.kind == fortran_stmt_kindt::LOGICAL_IF)
  {
    const auto &action = stmt.get<fortran_if_stmtt>().action;
    if(action)
      collect_assigned_labels(*action, labels);
  }
}

void fortran_typecheckt::collect_labels()
{
  for(const auto &stmt : unit.unit->statements)
  {
    collect_assigned_labels(*stmt, unit.assigned_labels);
    if(
      !stmt->label.empty() && unit.specification.count(stmt.get()) == 0 &&
      is_branch_target_kind(stmt->kind))
    {
      unit.branch_targets.insert(normalise_label(stmt->label));
    }
  }
  if(unit.unit->end && !unit.unit->end->label.empty())
    unit.branch_targets.insert(normalise_label(unit.unit->end->label));
}

void fortran_typecheckt::add_label(const fortran_stmtt &stmt, code_blockt &dest)
{
  if(stmt.label.empty())
    return;
  const std::string label = normalise_label(stmt.label);
  if(unit.branch_targets.count(label) == 0)
    return;
  code_labelt code{label, code_skipt{}};
  code.add_source_location() = stmt.location;
  code.code().add_source_location() = stmt.location;
  dest.add(std::move(code));
}

codet fortran_typecheckt::return_code(
  const source_locationt &location,
  const exprt &alternate)
{
  if(
    unit.kind == fortran_program_unitt::kindt::FUNCTION &&
    !has_character_result() && !has_entries())
  {
    fortran_exprt name{fortran_exprt::kindt::NAME};
    name.text = unit.result;
    name.location = location;
    code_frontend_returnt code{convert_designator(name)};
    code.add_source_location() = location;
    return std::move(code);
  }
  if(unit.alternate_returns != 0)
  {
    code_frontend_returnt code{
      alternate.is_nil() ? from_integer(0, integer_type()) : alternate};
    code.add_source_location() = location;
    return std::move(code);
  }
  code_frontend_returnt code;
  code.add_source_location() = location;
  return std::move(code);
}

codet fortran_typecheckt::assign(
  const exprt &target,
  const exprt &value,
  const source_locationt &location)
{
  if(is_character(target.type()))
    return character_assign(target, value, location);
  code_frontend_assignt code{target, convert_to(value, target.type())};
  code.add_source_location() = location;
  return std::move(code);
}

codet fortran_typecheckt::havoc(
  const exprt &target,
  const source_locationt &location)
{
  if(is_character(target.type()))
    return character_havoc(target, location);
  code_frontend_assignt code{
    target, side_effect_expr_nondett{target.type(), location}};
  code.add_source_location() = location;
  return std::move(code);
}

exprt fortran_typecheckt::evaluate_once(
  const exprt &value,
  code_blockt &dest,
  const source_locationt &location)
{
  const exprt simplified = simplify_expr(value, ns);
  if(simplified.is_constant())
    return simplified;
  const symbol_exprt temporary = new_temporary(value.type(), location);
  code_frontend_assignt code{temporary, value};
  code.add_source_location() = location;
  dest.add(std::move(code));
  return temporary;
}

code_blockt fortran_typecheckt::convert_statements()
{
  collect_labels();
  code_blockt statements;
  convert_block(unit.unit->body, statements);
  const source_locationt &end_location =
    unit.unit->end ? unit.unit->end->location
                   : unit.unit->statements.back()->location;
  if(unit.unit->end)
    add_label(*unit.unit->end, statements);
  // F2023 11.1.2: executing the END statement of a subprogram returns
  // from it, that of the main program terminates it
  statements.add(return_code(end_location));
  return statements;
}

code_blockt fortran_typecheckt::assemble_body(code_blockt statements)
{
  // the local variables, declared at the start so that branches never
  // enter their scope
  code_blockt body;
  for(const auto &local : unit.locals)
  {
    const symbolt &symbol = ns.lookup(local);
    code_frontend_declt decl{symbol_expr(symbol, symbol.location)};
    decl.add_source_location() = symbol.location;
    body.add(std::move(decl));
  }
  // the bounds of adjustable arrays, from the dummies of the entry
  // point; with ENTRY statements, a dispatch on the index of the entry
  // point first
  std::set<irep_idt> master_dummies;
  const std::string scope = id2string(unit.function) + "::";
  for(const auto &name : unit.dummies)
  {
    master_dummies.insert(scope + name);
    master_dummies.insert(scope + "$len_" + name);
  }
  auto setup = [&](std::size_t k, code_blockt &dest)
  {
    std::set<irep_idt> present;
    if(has_entries())
    {
      for(const auto &name : unit.entry_points[k].dummies)
      {
        present.insert(scope + name);
        present.insert(scope + "$len_" + name);
      }
    }
    for(const auto &assignment : unit.entry)
    {
      bool reads_absent_dummy = false;
      for(const auto &id : assignment.second)
      {
        if(
          has_entries() && master_dummies.count(id) != 0 &&
          present.count(id) == 0)
          reads_absent_dummy = true;
      }
      if(!reads_absent_dummy)
        dest.add(assignment.first);
    }
  };
  if(has_entries())
  {
    const symbol_exprt index{scope + "$entry", integer_type()};
    for(std::size_t k = 1; k < unit.entry_points.size(); ++k)
    {
      body.add(code_ifthenelset{
        equal_exprt{index, from_integer(k, integer_type())},
        code_gotot{"$setup" + std::to_string(k)}});
    }
    setup(0, body);
    body.add(code_gotot{"$start"});
    for(std::size_t k = 1; k < unit.entry_points.size(); ++k)
    {
      body.add(code_labelt{"$setup" + std::to_string(k), code_skipt{}});
      setup(k, body);
      body.add(code_gotot{entry_label(k)});
    }
    body.add(code_labelt{"$start", code_skipt{}});
  }
  else
    setup(0, body);
  if(!unit.automatic.empty() && has_entries())
  {
    error(
      unit.unit->first_statement().location,
      "automatic objects in a subprogram with ENTRY are not supported yet");
  }
  for(const auto &object : unit.automatic)
  {
    const symbolt &symbol = ns.lookup(object);
    code_frontend_declt decl{symbol_expr(symbol, symbol.location)};
    decl.add_source_location() = symbol.location;
    body.add(std::move(decl));
  }
  body.append(statements);
  body.add_source_location() = unit.unit->first_statement().location;
  return body;
}

void fortran_typecheckt::convert_block(
  const fortran_blockt &block,
  code_blockt &dest)
{
  for(const auto &node : block)
    convert_node(node, dest);
}

void fortran_typecheckt::convert_node(
  const fortran_nodet &node,
  code_blockt &dest)
{
  if(node.construct)
  {
    convert_construct(*node.construct, dest);
    return;
  }
  const fortran_stmtt &stmt = *node.stmt;
  using sk = fortran_stmt_kindt;
  if(stmt.kind == sk::ENTRY)
  {
    // F2023 15.6.2.6: execution of the entry point begins here; an ENTRY
    // statement that execution reaches has no effect
    for(std::size_t k = 1; k < unit.entry_points.size(); ++k)
    {
      if(unit.entry_points[k].stmt == &stmt)
        dest.add(code_labelt{entry_label(k), code_skipt{}});
    }
    return;
  }
  if(
    unit.specification.count(&stmt) != 0 || stmt.kind == sk::PROGRAM ||
    stmt.kind == sk::SUBROUTINE || stmt.kind == sk::FUNCTION ||
    stmt.kind == sk::CONTAINS)
  {
    return;
  }
  add_label(stmt, dest);
  convert_stmt(stmt, dest);
}

void fortran_typecheckt::convert_construct(
  const fortran_constructt &construct,
  code_blockt &dest)
{
  const fortran_stmtt &first = *construct.parts.front().stmt;
  add_label(first, dest);
  switch(construct.kind)
  {
  case fortran_constructt::kindt::DO:
    convert_do(construct, dest);
    return;
  case fortran_constructt::kindt::IF:
    convert_if(construct, dest);
    if(construct.end)
      add_label(*construct.end, dest);
    return;
  case fortran_constructt::kindt::SELECT_CASE:
  case fortran_constructt::kindt::WHERE:
  case fortran_constructt::kindt::FORALL:
  case fortran_constructt::kindt::BLOCK:
  case fortran_constructt::kindt::ASSOCIATE:
  case fortran_constructt::kindt::SELECT_TYPE:
  case fortran_constructt::kindt::SELECT_RANK:
  case fortran_constructt::kindt::CRITICAL:
    break;
  }
  error(first.location, "unsupported construct " + to_string(first.kind));
}

void fortran_typecheckt::convert_do(
  const fortran_constructt &construct,
  code_blockt &dest)
{
  const fortran_stmtt &stmt = *construct.parts.front().stmt;
  const auto &do_stmt = stmt.get<fortran_do_stmtt>();
  const source_locationt &location = stmt.location;
  using ct = fortran_do_stmtt::controlt;
  if(do_stmt.control == ct::CONCURRENT)
    error(location, "DO CONCURRENT is not supported yet");

  // F2023 11.1.7.4.1, F77 11.10.3: the loop parameters are evaluated
  // and the iteration count established before the DO variable is
  // defined
  code_blockt init;
  exprt condition;
  code_blockt increment;
  if(do_stmt.control == ct::COUNTED)
  {
    const exprt variable = convert_designator(*do_stmt.exprs[0]);
    const typet &type = variable.type();
    if(!is_integer(type) && !is_real(type))
      error(location, "the DO variable must be INTEGER or REAL");
    auto parameter = [&](const fortran_exprt &e)
    { return convert_to(convert_expr(e), type); };
    const exprt first =
      evaluate_once(parameter(*do_stmt.exprs[1]), init, location);
    const exprt last = parameter(*do_stmt.exprs[2]);
    const exprt step =
      do_stmt.exprs.size() > 3 && do_stmt.exprs[3]
        ? evaluate_once(parameter(*do_stmt.exprs[3]), init, location)
        : from_integer(1, type);
    // MAX(INT((m2 - m1 + m3) / m3), 0); the loop runs while it is
    // positive
    const typet count_type = is_integer(type) ? type : integer_type();
    const symbol_exprt count = new_temporary(count_type, location);
    init.add(assign(
      count,
      simplify_expr(
        convert_to(
          div_exprt{plus_exprt{minus_exprt{last, first}, step}, step},
          count_type),
        ns),
      location));
    init.add(assign(variable, first, location));
    condition =
      binary_relation_exprt{count, ID_gt, from_integer(0, count_type)};
    condition.add_source_location() = location;
    increment.add(assign(variable, plus_exprt{variable, step}, location));
    increment.add(
      assign(count, minus_exprt{count, from_integer(1, count_type)}, location));
  }
  else if(do_stmt.control == ct::WHILE)
    condition = to_bool(convert_expr(*do_stmt.exprs[0]));
  else
    condition = true_exprt{};

  loops.push_back(loopt{
    do_stmt.construct_name,
    new_internal_label("cycle"),
    new_internal_label("exit")});
  const loopt loop = loops.back();
  code_blockt body;
  convert_block(construct.parts.front().block, body);
  // a branch to the END DO statement continues with the next iteration
  if(construct.end)
    add_label(*construct.end, body);
  body.add(code_labelt{loop.cycle_label, code_skipt{}});
  body.append(increment);
  loops.pop_back();

  for(auto &code : init.statements())
    dest.add(std::move(code));
  code_whilet while_loop{condition, std::move(body)};
  while_loop.add_source_location() = location;
  dest.add(std::move(while_loop));
  dest.add(code_labelt{loop.exit_label, code_skipt{}});
}

void fortran_typecheckt::convert_if(
  const fortran_constructt &construct,
  code_blockt &dest)
{
  // IF THEN, ELSE IF and ELSE parts, nested from the last one
  std::vector<std::pair<exprt, code_blockt>> branches;
  for(const auto &part : construct.parts)
  {
    exprt condition = nil_exprt{};
    if(part.stmt->kind != fortran_stmt_kindt::ELSE)
    {
      condition =
        to_bool(convert_expr(*part.stmt->get<fortran_if_stmtt>().condition));
      condition.add_source_location() = part.stmt->location;
    }
    code_blockt block;
    convert_block(part.block, block);
    branches.emplace_back(std::move(condition), std::move(block));
  }
  codet else_code = code_skipt{};
  bool has_else = false;
  for(auto it = branches.rbegin(); it != branches.rend(); ++it)
  {
    if(it->first.is_nil())
    {
      else_code = std::move(it->second);
      has_else = true;
      continue;
    }
    code_ifthenelset code{it->first, std::move(it->second)};
    if(has_else)
      code.else_case() = std::move(else_code);
    code.add_source_location() = it->first.source_location();
    else_code = std::move(code);
    has_else = true;
  }
  dest.add(std::move(else_code));
}

void fortran_typecheckt::convert_stmt(
  const fortran_stmtt &stmt,
  code_blockt &dest)
{
  using sk = fortran_stmt_kindt;
  static const std::set<sk> branches{
    sk::ASSIGN,
    sk::GOTO,
    sk::COMPUTED_GOTO,
    sk::ASSIGNED_GOTO,
    sk::ARITHMETIC_IF};
  static const std::set<sk> input_output{
    sk::READ,
    sk::WRITE,
    sk::PRINT,
    sk::OPEN,
    sk::CLOSE,
    sk::INQUIRE,
    sk::BACKSPACE,
    sk::ENDFILE,
    sk::REWIND,
    sk::FLUSH};
  // PAUSE (deleted) suspends execution until the operator resumes it
  static const std::set<sk> no_effect{
    sk::CONTINUE, sk::PAUSE, sk::FORMAT, sk::DATA};

  if(stmt.kind == sk::ASSIGNMENT)
    convert_assignment(stmt, dest);
  else if(branches.count(stmt.kind) != 0)
    convert_goto(stmt, dest);
  else if(stmt.kind == sk::LOGICAL_IF)
  {
    const auto &logical_if = stmt.get<fortran_if_stmtt>();
    const exprt condition = to_bool(convert_expr(*logical_if.condition));
    code_blockt action;
    convert_stmt(*logical_if.action, action);
    code_ifthenelset code{condition, std::move(action)};
    code.add_source_location() = stmt.location;
    dest.add(std::move(code));
  }
  else if(no_effect.count(stmt.kind) != 0)
  {
    code_skipt skip;
    skip.add_source_location() = stmt.location;
    dest.add(std::move(skip));
  }
  else if(stmt.kind == sk::STOP || stmt.kind == sk::ERROR_STOP)
  {
    // F2023 11.4: execution of the program terminates
    code_assumet code{false_exprt{}};
    code.add_source_location() = stmt.location;
    dest.add(std::move(code));
  }
  else if(stmt.kind == sk::RETURN)
  {
    if(unit.kind == fortran_program_unitt::kindt::MAIN_PROGRAM)
      error(stmt.location, "RETURN in a main program");
    const auto &alternate = stmt.get<fortran_simple_stmtt>().expr;
    if(alternate && unit.alternate_returns == 0)
      error(stmt.location, "the subroutine has no alternate returns");
    if(alternate)
    {
      // F2023 15.6.2.7: an alternate return if 1 <= e <= n
      const exprt e = evaluate_once(
        convert_to(convert_expr(*alternate), integer_type()),
        dest,
        stmt.location);
      dest.add(return_code(
        stmt.location,
        if_exprt{
          and_exprt{
            binary_relation_exprt{e, ID_ge, from_integer(1, integer_type())},
            binary_relation_exprt{
              e, ID_le, from_integer(unit.alternate_returns, integer_type())}},
          e,
          from_integer(0, integer_type())}));
    }
    else
      dest.add(return_code(stmt.location));
  }
  else if(stmt.kind == sk::EXIT || stmt.kind == sk::CYCLE)
    convert_exit_cycle(stmt, dest);
  else if(stmt.kind == sk::CALL)
    convert_call(stmt, dest);
  else if(input_output.count(stmt.kind) != 0)
    convert_io(stmt, dest);
  else
    error(stmt.location, "unsupported statement " + to_string(stmt.kind));
}

void fortran_typecheckt::convert_assignment(
  const fortran_stmtt &stmt,
  code_blockt &dest)
{
  const auto &assignment = stmt.get<fortran_assignment_stmtt>();
  const exprt target = convert_designator(*assignment.lhs);
  const exprt value = convert_expr(*assignment.rhs);
  if(is_character(target.type()) != is_character(value.type()))
    error(stmt.location, "incompatible types in assignment");
  dest.add(assign(target, value, stmt.location));
}

void fortran_typecheckt::convert_exit_cycle(
  const fortran_stmtt &stmt,
  code_blockt &dest)
{
  const std::string &name = stmt.get<fortran_simple_stmtt>().name;
  const bool is_exit = stmt.kind == fortran_stmt_kindt::EXIT;
  // F2023 11.1.12, 11.1.7.4.4: the named DO construct, or the innermost
  const loopt *loop = nullptr;
  for(auto it = loops.rbegin(); it != loops.rend(); ++it)
  {
    if(name.empty() || it->name == name)
    {
      loop = &*it;
      break;
    }
  }
  if(loop == nullptr)
  {
    error(
      stmt.location,
      std::string{is_exit ? "EXIT" : "CYCLE"} +
        (name.empty() ? " outside a DO construct"
                      : " names no enclosing DO construct '" + name + "'"));
  }
  code_gotot code{is_exit ? loop->exit_label : loop->cycle_label};
  code.add_source_location() = stmt.location;
  dest.add(std::move(code));
}

void fortran_typecheckt::convert_goto(
  const fortran_stmtt &stmt,
  code_blockt &dest)
{
  const auto &go_to = stmt.get<fortran_goto_stmtt>();
  const source_locationt &location = stmt.location;
  auto jump = [&](const std::string &label)
  {
    code_gotot code{branch_target(label, location)};
    code.add_source_location() = location;
    return code;
  };
  auto conditional_jump = [&](exprt condition, const std::string &label)
  {
    code_ifthenelset code{std::move(condition), jump(label)};
    code.add_source_location() = location;
    dest.add(std::move(code));
  };

  using sk = fortran_stmt_kindt;
  if(stmt.kind == sk::GOTO)
    dest.add(jump(go_to.labels[0]));
  else if(stmt.kind == sk::ASSIGN)
  {
    // F77 10.3: the variable is defined with a statement label; here
    // its value is the label's number
    const exprt variable = convert_designator(*go_to.expr);
    if(!is_integer(variable.type()))
      error(location, "ASSIGN requires an INTEGER variable");
    dest.add(assign(
      variable,
      from_integer(
        string2integer(normalise_label(go_to.labels[0])), variable.type()),
      location));
  }
  else if(stmt.kind == sk::ASSIGNED_GOTO)
  {
    // F77 11.3: a branch to the statement whose label the variable has;
    // without a list, any label of an ASSIGN statement of the unit
    const exprt variable = convert_designator(*go_to.expr);
    if(!is_integer(variable.type()))
      error(location, "assigned GO TO requires an INTEGER variable");
    std::vector<std::string> labels;
    if(go_to.labels.empty())
    {
      for(const auto &label : unit.assigned_labels)
      {
        if(unit.branch_targets.count(label) != 0)
          labels.push_back(label);
      }
    }
    else
      labels = go_to.labels;
    for(const auto &label : labels)
    {
      conditional_jump(
        equal_exprt{
          variable,
          from_integer(
            string2integer(normalise_label(label)), variable.type())},
        label);
    }
  }
  else if(stmt.kind == sk::COMPUTED_GOTO)
  {
    // F2023 11.2.3 (obsolescent): the i-th label; no branch if i is out
    // of range
    const exprt selector = evaluate_once(
      convert_to(convert_expr(*go_to.expr), integer_type()), dest, location);
    for(std::size_t i = 0; i < go_to.labels.size(); ++i)
    {
      conditional_jump(
        equal_exprt{selector, from_integer(i + 1, integer_type())},
        go_to.labels[i]);
    }
  }
  else
  {
    INVARIANT(stmt.kind == sk::ARITHMETIC_IF, "a branch statement");
    // F2023 B.3.1 (deleted): the first, second or third label as the
    // value is negative, zero or positive
    const exprt value = convert_expr(*go_to.expr);
    if(!is_integer(value.type()) && !is_real(value.type()))
      error(location, "arithmetic IF requires an INTEGER or REAL expression");
    const exprt once = evaluate_once(value, dest, location);
    const exprt zero = from_integer(0, once.type());
    conditional_jump(binary_relation_exprt{once, ID_lt, zero}, go_to.labels[0]);
    conditional_jump(
      is_real(once.type()) ? exprt{ieee_float_equal_exprt{once, zero}}
                           : exprt{equal_exprt{once, zero}},
      go_to.labels[1]);
    dest.add(jump(go_to.labels[2]));
  }
}

void fortran_typecheckt::convert_call(
  const fortran_stmtt &stmt,
  code_blockt &dest)
{
  const auto &call = stmt.get<fortran_call_stmtt>();
  if(call.callee->kind != fortran_exprt::kindt::NAME)
    error(stmt.location, "type-bound procedures are not supported yet");
  const std::string &name = call.callee->text;
  entityt &entity = lookup(name, stmt.location);
  // an intrinsic subroutine, unless declared EXTERNAL or a dummy
  // argument (F2023 15.5.5.4)
  if(
    entity.kind == entityt::kindt::INTRINSIC ||
    (entity.kind == entityt::kindt::UNKNOWN && !entity.is_dummy &&
     is_standard_intrinsic(name, true)))
  {
    error(
      stmt.location,
      "intrinsic subroutine '" + name + "' is not supported yet");
  }
  if(
    entity.kind != entityt::kindt::UNKNOWN &&
    entity.kind != entityt::kindt::EXTERNAL)
  {
    error(stmt.location, "'" + name + "' is not a subroutine");
  }
  entity.kind = entityt::kindt::EXTERNAL;
  if(name == unit.name && unit.kind == fortran_program_unitt::kindt::SUBROUTINE)
    error(stmt.location, "recursive calls are not supported yet");

  // F2023 15.5.1, 15.6.2.7 (obsolescent): the alternate return
  // specifiers are not passed; as in gfortran, the subroutine returns
  // the number of the alternate return to take, or 0
  std::vector<std::string> alternate_returns;
  for(const auto &argument : call.arguments)
  {
    if(argument->kind == fortran_exprt::kindt::ALT_RETURN)
      alternate_returns.push_back(argument->text);
  }
  const typet return_type =
    alternate_returns.empty() ? typet{empty_typet{}} : integer_type();

  if(entity.is_dummy)
  {
    // F2023 15.5.3: a reference to the actual procedure
    exprt::operandst arguments =
      convert_arguments(call.arguments, 0, nullptr, 0, stmt.location);
    side_effect_expr_function_callt call_expr = call_dummy_procedure(
      entity, std::move(arguments), return_type, stmt.location);
    if(alternate_returns.empty())
    {
      code_expressiont code{std::move(call_expr)};
      code.add_source_location() = stmt.location;
      dest.add(std::move(code));
      return;
    }
    branch_on_alternate_return(
      call_expr, alternate_returns, stmt.location, dest);
    return;
  }

  const irep_idt callee = callee_id(entity);
  const symbolt *symbol = symbol_table.lookup(callee);
  exprt::operandst arguments;
  if(symbol == nullptr)
  {
    // an external subroutine that no Fortran file defines, for example
    // one written in C: declare it with the types of this call
    arguments = convert_arguments(call.arguments, 0, nullptr, 0, stmt.location);
    code_typet::parameterst parameters;
    for(const auto &argument : arguments)
      parameters.emplace_back(argument.type());
    symbolt declaration{
      callee, code_typet{std::move(parameters), return_type}, ID_fortran};
    declaration.base_name = callee;
    declaration.pretty_name = callee;
    declaration.location = stmt.location;
    // as gfortran does, it is called as a C function would be
    declaration.mode = ID_C;
    symbol_table.add(declaration);
    symbol = symbol_table.lookup(callee);
  }
  else
  {
    if(symbol->type.id() != ID_code)
      error(stmt.location, "'" + name + "' is not a subroutine");
    arguments = convert_arguments(
      call.arguments, 0, &to_code_type(symbol->type), 0, stmt.location);
    if(
      !alternate_returns.empty() &&
      to_code_type(symbol->type).return_type() != return_type)
    {
      error(stmt.location, "'" + name + "' has no alternate returns");
    }
  }
  const typet &type = to_code_type(symbol->type).return_type();
  side_effect_expr_function_callt call_expr{
    symbol_expr(*symbol, stmt.location),
    std::move(arguments),
    type.id() == ID_code ? typet{empty_typet{}} : type,
    stmt.location};
  if(alternate_returns.empty())
  {
    code_expressiont code{std::move(call_expr)};
    code.add_source_location() = stmt.location;
    dest.add(std::move(code));
    return;
  }
  branch_on_alternate_return(call_expr, alternate_returns, stmt.location, dest);
}

void fortran_typecheckt::branch_on_alternate_return(
  const exprt &call,
  const std::vector<std::string> &labels,
  const source_locationt &location,
  code_blockt &dest)
{
  const symbol_exprt which = new_temporary(integer_type(), location);
  dest.add(assign(which, call, location));
  for(std::size_t i = 0; i < labels.size(); ++i)
  {
    code_ifthenelset code{
      equal_exprt{which, from_integer(i + 1, integer_type())},
      code_gotot{branch_target(labels[i], location)}};
    code.add_source_location() = location;
    dest.add(std::move(code));
  }
}

void fortran_typecheckt::convert_io_items(
  const fortran_exprst &items,
  bool is_input,
  code_blockt &dest)
{
  using kt = fortran_exprt::kindt;
  for(const auto &item : items)
  {
    const source_locationt &location = item->location;
    if(item->kind == kt::IMPLIED_DO)
    {
      // F2023 12.6.3: the items for each value of the DO variable
      const exprt variable = convert_designator(*item->control[0]);
      const typet &type = variable.type();
      if(!is_integer(type))
        error(location, "the implied-DO variable must be INTEGER");
      const exprt first = evaluate_once(
        convert_to(convert_expr(*item->control[1]), type), dest, location);
      const exprt last = convert_to(convert_expr(*item->control[2]), type);
      const exprt step =
        item->control.size() > 3 && item->control[3]
          ? evaluate_once(
              convert_to(convert_expr(*item->control[3]), type), dest, location)
          : from_integer(1, type);
      const exprt count_value =
        div_exprt{plus_exprt{minus_exprt{last, first}, step}, step};
      code_blockt body;
      convert_io_items(item->operands, is_input, body);
      if(body.statements().empty())
      {
        // nothing to do but define the DO variable: its value after
        // MAX(count, 0) iterations
        const symbol_exprt count = new_temporary(type, location);
        dest.add(assign(count, count_value, location));
        dest.add(assign(
          variable,
          plus_exprt{
            first,
            mult_exprt{
              if_exprt{
                binary_relation_exprt{count, ID_gt, from_integer(0, type)},
                count,
                from_integer(0, type)},
              step}},
          location));
        continue;
      }
      const symbol_exprt count = new_temporary(type, location);
      dest.add(assign(count, count_value, location));
      dest.add(assign(variable, first, location));
      body.add(assign(variable, plus_exprt{variable, step}, location));
      body.add(
        assign(count, minus_exprt{count, from_integer(1, type)}, location));
      code_whilet loop{
        binary_relation_exprt{count, ID_gt, from_integer(0, type)},
        std::move(body)};
      loop.add_source_location() = location;
      dest.add(std::move(loop));
      continue;
    }
    if(is_input)
    {
      // the value read is not modelled
      if(item->kind == kt::NAME)
      {
        entityt &entity = lookup(item->text, location);
        if(!entity.dimensions.empty())
        {
          if(!has_own_storage(entity))
          {
            // each element, in a loop
            const auto count = element_count(entity);
            if(!count.has_value())
            {
              error(
                location,
                "reading an assumed-size or adjustable array is not "
                "supported yet");
            }
            const symbol_exprt k = new_temporary(integer_type(8), location);
            dest.add(assign(k, from_integer(0, integer_type(8)), location));
            code_blockt body;
            body.add(havoc(element_at(entity, k, location), location));
            body.add(assign(
              k, plus_exprt{k, from_integer(1, integer_type(8))}, location));
            code_whilet loop{
              binary_relation_exprt{
                k, ID_lt, from_integer(*count, integer_type(8))},
              std::move(body)};
            loop.add_source_location() = location;
            dest.add(std::move(loop));
            continue;
          }
          const symbol_exprt array =
            symbol_expr(variable_symbol(entity), location);
          dest.add(assign(
            array, side_effect_expr_nondett{array.type(), location}, location));
          continue;
        }
      }
      dest.add(havoc(convert_designator(*item), location));
      continue;
    }
    // an output item: evaluated, for its function references and so
    // that checks of array subscripts apply; the output is discarded
    if(item->kind == kt::NAME)
    {
      entityt &entity = lookup(item->text, location);
      if(!entity.dimensions.empty())
        continue;
    }
    code_expressiont code{convert_expr(*item)};
    code.add_source_location() = location;
    dest.add(std::move(code));
  }
}

void fortran_typecheckt::convert_io(
  const fortran_stmtt &stmt,
  code_blockt &dest)
{
  // Input/output is not modelled. Output is discarded and succeeds. The
  // input is unknown: READ gives the variables nondeterministic values,
  // and may meet an end-of-file, end-of-record or error condition
  // (F2023 12.11), which IOSTAT=, END=, EOR= and ERR= then report.
  const auto &io = stmt.get<fortran_io_stmtt>();
  using kt = fortran_exprt::kindt;
  using sk = fortran_stmt_kindt;
  const bool is_input = stmt.kind == sk::READ;
  const fortran_exprt *iostat = nullptr;
  std::map<std::string, std::string> branches;
  for(std::size_t i = 0; i < io.control.size(); ++i)
  {
    const fortran_exprt &specifier = *io.control[i];
    if(specifier.kind == kt::KEYWORD)
    {
      const std::string &keyword = specifier.text;
      // the specifiers that define a variable with a value that is
      // not modelled: those of INQUIRE (F2023 12.10.2) other than the
      // unit, file and branch, and SIZE=, NEWUNIT= and ID=
      static const std::set<std::string> not_defined{
        "unit",
        "file",
        "err",
        "end",
        "eor",
        "fmt",
        "nml",
        "rec",
        "iostat",
        "iomsg"};
      if(keyword == "iostat")
        iostat = specifier.operands[0].get();
      else if(keyword == "err" || keyword == "end" || keyword == "eor")
      {
        const fortran_exprt &label = *specifier.operands[0];
        if(label.kind != kt::INTEGER_LITERAL)
          error(label.location, "the " + keyword + "= specifier is a label");
        branches[keyword] = label.text;
      }
      else if(
        (stmt.kind == sk::INQUIRE && not_defined.count(keyword) == 0) ||
        keyword == "size" || keyword == "newunit" || keyword == "id")
      {
        dest.add(havoc(
          convert_designator(*specifier.operands[0]), specifier.location));
      }
      continue;
    }
    // an internal file (F2023 12.4) that WRITE defines
    if(
      i == 0 && stmt.kind == sk::WRITE &&
      (specifier.kind == kt::NAME || specifier.kind == kt::PART_REF))
    {
      const std::string &name = specifier.kind == kt::NAME
                                  ? specifier.text
                                  : specifier.operands[0]->text;
      entityt &entity = lookup(name, specifier.location);
      if(
        entity.kind == entityt::kindt::VARIABLE ||
        entity.kind == entityt::kindt::UNKNOWN)
      {
        if(entity.type.is_nil())
          entity.type = implicit_type(name, entity.location);
        if(is_character(entity.type))
        {
          if(!entity.dimensions.empty() && specifier.kind == kt::NAME)
            error(
              specifier.location,
              "internal files that are arrays are not supported yet");
          dest.add(havoc(convert_designator(specifier), specifier.location));
        }
      }
    }
  }
  if(stmt.kind == sk::READ || stmt.kind == sk::WRITE || stmt.kind == sk::PRINT)
    convert_io_items(io.items, is_input, dest);
  else if(stmt.kind == sk::INQUIRE)
  {
    // INQUIRE (IOLENGTH=) output-item-list: the items are evaluated
    convert_io_items(io.items, false, dest);
  }
  else if(!io.items.empty())
    error(stmt.location, "unexpected input/output list");

  const source_locationt &location = stmt.location;
  if(!is_input)
  {
    if(iostat != nullptr)
    {
      dest.add(assign(
        convert_designator(*iostat),
        from_integer(0, integer_type()),
        location));
    }
    return;
  }
  // the outcome as gfortran's IOSTAT= value: 0, an error (positive),
  // end of file (-1) or end of record (-2)
  const symbol_exprt outcome = new_temporary(integer_type(), location);
  dest.add(assign(
    outcome, side_effect_expr_nondett{integer_type(), location}, location));
  const exprt zero = from_integer(0, integer_type());
  const exprt is_error = binary_relation_exprt{outcome, ID_gt, zero};
  const exprt is_end = equal_exprt{outcome, from_integer(-1, integer_type())};
  const exprt is_eor = equal_exprt{outcome, from_integer(-2, integer_type())};
  exprt::operandst possible{equal_exprt{outcome, zero}};
  if(iostat != nullptr || branches.count("err") != 0)
    possible.push_back(is_error);
  if(iostat != nullptr || branches.count("end") != 0)
    possible.push_back(is_end);
  if(iostat != nullptr || branches.count("eor") != 0)
    possible.push_back(is_eor);
  // a condition that the statement does not handle terminates the
  // program (F2023 12.11.1)
  code_assumet handled{disjunction(possible)};
  handled.add_source_location() = location;
  dest.add(std::move(handled));
  if(iostat != nullptr)
    dest.add(assign(convert_designator(*iostat), outcome, location));
  for(const auto &branch : branches)
  {
    const exprt &condition = branch.first == "err"   ? is_error
                             : branch.first == "end" ? is_end
                                                     : is_eor;
    code_ifthenelset code{
      condition, code_gotot{branch_target(branch.second, location)}};
    code.add_source_location() = location;
    dest.add(std::move(code));
  }
}
